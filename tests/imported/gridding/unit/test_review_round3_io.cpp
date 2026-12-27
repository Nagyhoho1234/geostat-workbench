// =============================================================================
//  tests/unit/test_review_round3_io.cpp — regression tests for the third
//  review round of gs_io:
//    * safe save: destination open in another program (retry, in-place
//      fallback for .grd, clear error for .gproj), exclusive + flushed temp
//      file, sweep of stale "<dest>.~xxxxxxxx" temp files
//    * XLS (BIFF) / XLSX / ODS: a stray cell far away from the data must not
//      make the reader allocate a rows x cols dense table
//    * Surfer 6 grids with non-finite extents are rejected
//    * locale-independent USGS DEM writer
//    * ZIP member pre-allocation rule, one-shot stream size probe (GSB reader)
//  Every malformed input is tiny and must yield an error Result — never a
//  crash, a hang or a multi-GB allocation.
// =============================================================================

#include "excel_codec.hpp"
#include "gdal_grids.hpp"
#include "gs_io_internal.hpp"
#include "project_io.hpp"
#include "surfer_grd.hpp"
#include "tabular_text.hpp"
#include "vector_codecs.hpp"

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <atomic>
#include <chrono>
#include <clocale>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>
#include <span>
#include <sstream>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>
#include <iterator>
#include <system_error>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <sys/stat.h>
#endif

using namespace gs::core;
using namespace gs::io;

namespace {

namespace fs = std::filesystem;

fs::path make_temp_dir(const char* tag) {
    static std::atomic<uint64_t> seq{0};
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    fs::path p = fs::temp_directory_path() /
                 (std::string("gs_review3_") + tag + "_" + std::to_string(stamp) + "_" +
                  std::to_string(++seq));
    fs::create_directories(p);
    return p;
}

struct TempDir {
    fs::path path;
    explicit TempDir(const char* tag) : path(make_temp_dir(tag)) {}
    ~TempDir() {
        std::error_code ec;
        fs::remove_all(path, ec);
    }
    TempDir(const TempDir&) = delete;
    TempDir& operator=(const TempDir&) = delete;
};

void write_bytes(const fs::path& p, std::span<const uint8_t> bytes) {
    std::ofstream ofs(p, std::ios::binary | std::ios::trunc);
    ofs.write(reinterpret_cast<const char*>(bytes.data()),
              static_cast<std::streamsize>(bytes.size()));
}

void write_text(const fs::path& p, std::string_view s) {
    std::ofstream ofs(p, std::ios::binary | std::ios::trunc);
    ofs.write(s.data(), static_cast<std::streamsize>(s.size()));
}

std::vector<uint8_t> read_bytes(const fs::path& p) {
    std::ifstream ifs(p, std::ios::binary);
    return std::vector<uint8_t>((std::istreambuf_iterator<char>(ifs)),
                                std::istreambuf_iterator<char>());
}

std::vector<uint8_t> bytes_of(std::string_view s) {
    return std::vector<uint8_t>(s.begin(), s.end());
}

// Names of the "<anything>.~xxxxxxxx" temp files left in `dir`.
std::vector<std::string> temp_files_in(const fs::path& dir) {
    std::vector<std::string> out;
    for (const auto& entry : fs::directory_iterator(dir)) {
        const std::string name = entry.path().filename().string();
        if (name.find(".~") != std::string::npos) out.push_back(name);
    }
    return out;
}

void age_file(const fs::path& p, std::chrono::hours age) {
    fs::last_write_time(p, fs::file_time_type::clock::now() - age);
}

Grid2D small_grid(double base) {
    Grid2D g;
    g.geom = GridGeometry{2, 2, 0.0, 1.0, 0.0, 1.0};
    g.z = {base, base + 1.0, base + 2.0, base + 3.0};
    return g;
}

ProjectDoc small_project(const char* title) {
    ProjectDoc d;
    d.manifest.schema_version = "1.0";
    d.manifest.app_version = "0.1.0-test";
    d.manifest.created_utc = "2026-12-21T08:00:00Z";
    d.manifest.modified_utc = "2026-12-21T09:30:00Z";
    d.manifest.units = "cm";
    d.scene = nlohmann::json{{"title", title}, {"plots", nlohmann::json::array()}};
    return d;
}

#ifdef _WIN32
// Keeps `p` open the way a viewer / indexer does: without FILE_SHARE_DELETE,
// so the file can neither be renamed over nor deleted while the handle lives.
class HeldOpen {
public:
    HeldOpen(const fs::path& p, bool share_write)
        : h_(::CreateFileW(p.c_str(), GENERIC_READ,
                           FILE_SHARE_READ | (share_write ? FILE_SHARE_WRITE : 0u), nullptr,
                           OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr)) {}
    ~HeldOpen() { release(); }
    HeldOpen(const HeldOpen&) = delete;
    HeldOpen& operator=(const HeldOpen&) = delete;
    [[nodiscard]] bool ok() const noexcept { return h_ != INVALID_HANDLE_VALUE; }
    void release() noexcept {
        if (h_ != INVALID_HANDLE_VALUE) ::CloseHandle(h_);
        h_ = INVALID_HANDLE_VALUE;
    }

private:
    HANDLE h_;
};
#endif

// Switches LC_NUMERIC to a comma-decimal locale for the scope; ok() is false
// when no such locale is installed (the test is then skipped).
class CommaDecimalLocale {
public:
    CommaDecimalLocale() {
        const char* prev = std::setlocale(LC_NUMERIC, nullptr);
        saved_ = prev ? prev : "C";
        for (const char* name : {"de_DE.UTF-8", "de_DE.utf8", "de_DE", "German_Germany.1252",
                                 "German", "hu_HU.UTF-8", "Hungarian"}) {
            if (std::setlocale(LC_NUMERIC, name) != nullptr) {
                const std::lconv* lc = std::localeconv();
                if (lc && lc->decimal_point && lc->decimal_point[0] == ',') {
                    ok_ = true;
                    return;
                }
            }
        }
        std::setlocale(LC_NUMERIC, saved_.c_str());
    }
    ~CommaDecimalLocale() { std::setlocale(LC_NUMERIC, saved_.c_str()); }
    CommaDecimalLocale(const CommaDecimalLocale&) = delete;
    CommaDecimalLocale& operator=(const CommaDecimalLocale&) = delete;
    [[nodiscard]] bool ok() const noexcept { return ok_; }

private:
    std::string saved_;
    bool ok_{false};
};

// --- Minimal ZIP writer (stored entries) for crafted XLSX / ODS packages -----

uint32_t crc32_of(std::string_view data) {
    uint32_t crc = 0xFFFFFFFFu;
    for (const char ch : data) {
        crc ^= static_cast<uint8_t>(ch);
        for (int k = 0; k < 8; ++k) crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
    }
    return ~crc;
}

void put16(std::string& out, uint16_t v) {
    out.push_back(static_cast<char>(v & 0xFFu));
    out.push_back(static_cast<char>((v >> 8) & 0xFFu));
}

void put32(std::string& out, uint32_t v) {
    put16(out, static_cast<uint16_t>(v & 0xFFFFu));
    put16(out, static_cast<uint16_t>((v >> 16) & 0xFFFFu));
}

std::string make_stored_zip(const std::vector<std::pair<std::string, std::string>>& entries) {
    std::string out;
    std::string central;
    for (const auto& [name, data] : entries) {
        const auto offset = static_cast<uint32_t>(out.size());
        const uint32_t crc = crc32_of(data);
        const auto size = static_cast<uint32_t>(data.size());
        const auto name_len = static_cast<uint16_t>(name.size());

        put32(out, 0x04034B50u);  // local file header
        put16(out, 20);           // version needed
        put16(out, 0);            // flags
        put16(out, 0);            // method: stored
        put16(out, 0);            // time
        put16(out, 0x21);         // date (1980-01-01)
        put32(out, crc);
        put32(out, size);
        put32(out, size);
        put16(out, name_len);
        put16(out, 0);
        out += name;
        out += data;

        put32(central, 0x02014B50u);  // central directory header
        put16(central, 20);
        put16(central, 20);
        put16(central, 0);
        put16(central, 0);
        put16(central, 0);
        put16(central, 0x21);
        put32(central, crc);
        put32(central, size);
        put32(central, size);
        put16(central, name_len);
        put16(central, 0);  // extra
        put16(central, 0);  // comment
        put16(central, 0);  // disk
        put16(central, 0);  // internal attrs
        put32(central, 0);  // external attrs
        put32(central, offset);
        central += name;
    }
    const auto cd_offset = static_cast<uint32_t>(out.size());
    const auto cd_size = static_cast<uint32_t>(central.size());
    out += central;
    put32(out, 0x06054B50u);  // end of central directory
    put16(out, 0);
    put16(out, 0);
    put16(out, static_cast<uint16_t>(entries.size()));
    put16(out, static_cast<uint16_t>(entries.size()));
    put32(out, cd_size);
    put32(out, cd_offset);
    put16(out, 0);
    return out;
}

// A complete single-sheet XLSX package around the given <sheetData> body.
std::string make_xlsx(std::string_view sheet_data) {
    const std::string sheet =
        "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>"
        "<worksheet xmlns=\"http://schemas.openxmlformats.org/spreadsheetml/2006/main\">"
        "<sheetData>" + std::string(sheet_data) + "</sheetData></worksheet>";
    return make_stored_zip({
        {"[Content_Types].xml",
         "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>"
         "<Types xmlns=\"http://schemas.openxmlformats.org/package/2006/content-types\">"
         "<Default Extension=\"rels\" "
         "ContentType=\"application/vnd.openxmlformats-package.relationships+xml\"/>"
         "<Default Extension=\"xml\" ContentType=\"application/xml\"/>"
         "<Override PartName=\"/xl/workbook.xml\" ContentType=\"application/"
         "vnd.openxmlformats-officedocument.spreadsheetml.sheet.main+xml\"/>"
         "<Override PartName=\"/xl/worksheets/sheet1.xml\" ContentType=\"application/"
         "vnd.openxmlformats-officedocument.spreadsheetml.worksheet+xml\"/>"
         "</Types>"},
        {"_rels/.rels",
         "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>"
         "<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\">"
         "<Relationship Id=\"rId1\" Type=\"http://schemas.openxmlformats.org/officeDocument/"
         "2006/relationships/officeDocument\" Target=\"xl/workbook.xml\"/>"
         "</Relationships>"},
        {"xl/workbook.xml",
         "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>"
         "<workbook xmlns=\"http://schemas.openxmlformats.org/spreadsheetml/2006/main\" "
         "xmlns:r=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships\">"
         "<sheets><sheet name=\"Sheet1\" sheetId=\"1\" r:id=\"rId1\"/></sheets></workbook>"},
        {"xl/_rels/workbook.xml.rels",
         "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>"
         "<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\">"
         "<Relationship Id=\"rId1\" Type=\"http://schemas.openxmlformats.org/officeDocument/"
         "2006/relationships/worksheet\" Target=\"worksheets/sheet1.xml\"/>"
         "</Relationships>"},
        {"xl/worksheets/sheet1.xml", sheet},
    });
}

// A complete single-table ODS package around the given <table:table> body.
std::string make_ods(std::string_view table_body) {
    const std::string content =
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>"
        "<office:document-content "
        "xmlns:office=\"urn:oasis:names:tc:opendocument:xmlns:office:1.0\" "
        "xmlns:table=\"urn:oasis:names:tc:opendocument:xmlns:table:1.0\" "
        "xmlns:text=\"urn:oasis:names:tc:opendocument:xmlns:text:1.0\" office:version=\"1.2\">"
        "<office:body><office:spreadsheet><table:table table:name=\"Sheet1\">" +
        std::string(table_body) +
        "</table:table></office:spreadsheet></office:body></office:document-content>";
    return make_stored_zip({
        {"mimetype", "application/vnd.oasis.opendocument.spreadsheet"},
        {"META-INF/manifest.xml",
         "<?xml version=\"1.0\" encoding=\"UTF-8\"?>"
         "<manifest:manifest xmlns:manifest=\"urn:oasis:names:tc:opendocument:xmlns:manifest:1.0\" "
         "manifest:version=\"1.2\">"
         "<manifest:file-entry manifest:full-path=\"/\" "
         "manifest:media-type=\"application/vnd.oasis.opendocument.spreadsheet\"/>"
         "<manifest:file-entry manifest:full-path=\"content.xml\" manifest:media-type=\"text/xml\"/>"
         "</manifest:manifest>"},
        {"content.xml", content},
    });
}

bool mentions_sparse(const Error& e) {
    return e.message.find("too sparse") != std::string::npos;
}

// Offsets of the BIFF NUMBER records (opcode 0x0203, length 14) in a stream
// produced by write_biff8().
std::vector<size_t> biff_number_records(const std::vector<uint8_t>& b) {
    std::vector<size_t> out;
    size_t pos = 0;
    while (pos + 4 <= b.size()) {
        const auto op = static_cast<uint16_t>(b[pos] | (b[pos + 1] << 8));
        const auto len = static_cast<uint16_t>(b[pos + 2] | (b[pos + 3] << 8));
        if (op == 0x0203u && len == 14) out.push_back(pos);
        pos += 4u + len;
    }
    return out;
}

void set_biff_cell_position(std::vector<uint8_t>& b, size_t record, uint16_t row, uint16_t col) {
    b[record + 4] = static_cast<uint8_t>(row & 0xFFu);
    b[record + 5] = static_cast<uint8_t>(row >> 8);
    b[record + 6] = static_cast<uint8_t>(col & 0xFFu);
    b[record + 7] = static_cast<uint8_t>(col >> 8);
}

template <typename T>
void put(std::vector<uint8_t>& out, T v) {
    const auto old = out.size();
    out.resize(old + sizeof(T));
    std::memcpy(out.data() + old, &v, sizeof(T));
}

} // namespace

// =============================================================================
//  Safe save
// =============================================================================

TEST_CASE("review3: temp-file names are recognised exactly", "[review3][io][atomic]") {
    using detail::is_temp_name_for;
    REQUIRE(is_temp_name_for("g.grd", "g.grd.~0123abcd"));
    REQUIRE(is_temp_name_for("g.grd", "g.grd.~ffffffff"));
    // What make_unique_temp_path() produces is always recognised.
    const fs::path made = detail::make_unique_temp_path(fs::path("dir") / "My Map.gproj");
    REQUIRE(is_temp_name_for("My Map.gproj", made.filename()));

    REQUIRE_FALSE(is_temp_name_for("g.grd", "g.grd"));
    REQUIRE_FALSE(is_temp_name_for("g.grd", "g.grd.~0123abc"));    // 7 digits
    REQUIRE_FALSE(is_temp_name_for("g.grd", "g.grd.~0123abcde"));  // 9 digits
    REQUIRE_FALSE(is_temp_name_for("g.grd", "g.grd.~0123ABCD"));   // upper case: not ours
    REQUIRE_FALSE(is_temp_name_for("g.grd", "g.grd.~0123abcg"));   // not hex
    REQUIRE_FALSE(is_temp_name_for("g.grd", "g.grd.-0123abcd"));
    REQUIRE_FALSE(is_temp_name_for("g.grd", "h.grd.~0123abcd"));   // another destination
    REQUIRE_FALSE(is_temp_name_for("g.grd", "xg.grd.~0123abcd"));
    REQUIRE_FALSE(is_temp_name_for("", ".~0123abcd"));
}

TEST_CASE("review3: stale temp files of a destination are swept, everything else is kept",
          "[review3][io][atomic]") {
    const TempDir dir("sweep");
    const fs::path dest = dir.path / "g.grd";
    const fs::path stale = dir.path / "g.grd.~0123abcd";
    const fs::path stale2 = dir.path / "g.grd.~deadbeef";
    const fs::path fresh = dir.path / "g.grd.~89abcdef";
    const fs::path foreign_upper = dir.path / "g.grd.~00FFAA11";   // not our naming
    const fs::path other_dest = dir.path / "other.grd.~0123abcd";  // another file's temp
    const fs::path backup = dir.path / "g.grd.bak";
    for (const fs::path& p : {dest, stale, stale2, fresh, foreign_upper, other_dest, backup}) {
        write_text(p, "x");
    }
    for (const fs::path& p : {dest, stale, stale2, foreign_upper, other_dest, backup}) {
        age_file(p, std::chrono::hours(48));
    }

    REQUIRE(detail::sweep_stale_temp_files(dest) == 2);
    REQUIRE_FALSE(fs::exists(stale));
    REQUIRE_FALSE(fs::exists(stale2));
    REQUIRE(fs::exists(fresh));          // may belong to a save in progress
    REQUIRE(fs::exists(foreign_upper));
    REQUIRE(fs::exists(other_dest));
    REQUIRE(fs::exists(backup));
    REQUIRE(fs::exists(dest));

    // Nothing left to do; a missing directory is not an error either.
    REQUIRE(detail::sweep_stale_temp_files(dest) == 0);
    REQUIRE(detail::sweep_stale_temp_files(dir.path / "no_such_dir" / "g.grd") == 0);
    // An explicit age of zero takes the fresh one as well.
    REQUIRE(detail::sweep_stale_temp_files(dest, 0) == 1);
    REQUIRE_FALSE(fs::exists(fresh));
}

TEST_CASE("review3: saving sweeps the stale temp files a crashed save left behind",
          "[review3][io][atomic][surfer]") {
    const TempDir dir("sweep_on_save");
    const fs::path dest = dir.path / "g.grd";
    const fs::path stale = dir.path / "g.grd.~0a0b0c0d";
    const fs::path fresh = dir.path / "g.grd.~1a1b1c1d";
    write_text(stale, "half written");
    write_text(fresh, "another process, right now");
    age_file(stale, std::chrono::hours(72));

    JobContext job;
    REQUIRE(save_surfer_grd(small_grid(1.0), dest.string(), SurferGrdFormat::Surfer7Binary, job)
                .has_value());
    REQUIRE_FALSE(fs::exists(stale));
    REQUIRE(fs::exists(fresh));
    REQUIRE(load_surfer_grd(dest.string(), job).has_value());
}

TEST_CASE("review3: atomic_write_file creates, replaces and reports failures",
          "[review3][io][atomic]") {
    const TempDir dir("atomic_write");
    const fs::path dest = dir.path / "data.bin";

    const auto first = bytes_of("first version");
    auto w = detail::atomic_write_file(dest, first);
    REQUIRE(w.ok());
    REQUIRE_FALSE(w.wrote_in_place);
    REQUIRE(read_bytes(dest) == first);

    // Shorter contents fully replace longer ones.
    const auto second = bytes_of("2nd");
    w = detail::atomic_write_file(dest, second);
    REQUIRE(w.ok());
    REQUIRE(read_bytes(dest) == second);

    // Empty payloads are legal.
    w = detail::atomic_write_file(dest, {});
    REQUIRE(w.ok());
    REQUIRE(fs::file_size(dest) == 0);
    REQUIRE(temp_files_in(dir.path).empty());

    // No directory: the temp file cannot be created, nothing is left behind.
    w = detail::atomic_write_file(dir.path / "missing_dir" / "data.bin", first);
    REQUIRE_FALSE(w.ok());
    REQUIRE(w.failed == detail::AtomicWriteStage::OpenTemp);
    REQUIRE(static_cast<bool>(w.ec));
    REQUIRE_FALSE(w.detail().empty());

    // The destination is a directory: the temp is written but cannot be
    // swapped in, and is removed again.
    const fs::path as_dir = dir.path / "is_a_dir";
    fs::create_directories(as_dir);
    w = detail::atomic_write_file(as_dir, first, {.allow_in_place_fallback = true});
    REQUIRE_FALSE(w.ok());
    REQUIRE(w.failed == detail::AtomicWriteStage::Replace);
    REQUIRE(fs::is_directory(as_dir));
    REQUIRE(temp_files_in(dir.path).empty());
}

#ifdef _WIN32

TEST_CASE("review3: a .grd open in another program is still saved (in-place fallback)",
          "[review3][io][atomic][surfer][windows]") {
    const TempDir dir("grd_shared_lock");
    const fs::path dest = dir.path / "g.grd";
    JobContext job;
    REQUIRE(save_surfer_grd(small_grid(1.0), dest.string(), SurferGrdFormat::Surfer7Binary, job)
                .has_value());

    // A viewer keeps the file open for reading and lets others write, but not
    // delete / rename: MoveFileExW over it fails with ERROR_ACCESS_DENIED.
    HeldOpen viewer(dest, /*share_write=*/true);
    REQUIRE(viewer.ok());

    auto saved = save_surfer_grd(small_grid(5.0), dest.string(), SurferGrdFormat::Surfer7Binary, job);
    if (!saved) FAIL(saved.error().message << " / " << saved.error().detail);
    REQUIRE(temp_files_in(dir.path).empty());

    auto back = load_surfer_grd(dest.string(), job);
    REQUIRE(back.has_value());
    REQUIRE(back->z == std::vector<double>{5.0, 6.0, 7.0, 8.0});

    // A smaller file written in place must not keep the old tail.
    Grid2D big;
    big.geom = GridGeometry{8, 8, 0.0, 7.0, 0.0, 7.0};
    big.z.assign(64, 2.5);
    big.z[0] = 1.0;
    REQUIRE(save_surfer_grd(big, dest.string(), SurferGrdFormat::Surfer7Binary, job).has_value());
    const auto big_size = fs::file_size(dest);
    REQUIRE(save_surfer_grd(small_grid(9.0), dest.string(), SurferGrdFormat::Surfer7Binary, job)
                .has_value());
    REQUIRE(fs::file_size(dest) < big_size);
    back = load_surfer_grd(dest.string(), job);
    REQUIRE(back.has_value());
    REQUIRE(back->z == std::vector<double>{9.0, 10.0, 11.0, 12.0});
    REQUIRE(temp_files_in(dir.path).empty());
}

TEST_CASE("review3: a .grd locked against writing fails with a clear message, original intact",
          "[review3][io][atomic][surfer][windows]") {
    const TempDir dir("grd_exclusive_lock");
    const fs::path dest = dir.path / "g.grd";
    JobContext job;
    REQUIRE(save_surfer_grd(small_grid(1.0), dest.string(), SurferGrdFormat::Surfer7Binary, job)
                .has_value());
    const auto original = read_bytes(dest);

    {
        HeldOpen exclusive(dest, /*share_write=*/false);
        REQUIRE(exclusive.ok());
        auto saved =
            save_surfer_grd(small_grid(5.0), dest.string(), SurferGrdFormat::Surfer7Binary, job);
        REQUIRE_FALSE(saved.has_value());
        INFO(saved.error().message << " / " << saved.error().detail);
        REQUIRE(saved.error().message.find("open in another program") != std::string::npos);
        REQUIRE(temp_files_in(dir.path).empty());
    }
    REQUIRE(read_bytes(dest) == original);

    // Released: the next save goes through.
    REQUIRE(save_surfer_grd(small_grid(5.0), dest.string(), SurferGrdFormat::Surfer7Binary, job)
                .has_value());
    auto back = load_surfer_grd(dest.string(), job);
    REQUIRE(back.has_value());
    REQUIRE(back->z[0] == 5.0);
}

TEST_CASE("review3: a project open in another program is never overwritten in place",
          "[review3][io][atomic][project][windows]") {
    const TempDir dir("gproj_lock");
    const fs::path dest = dir.path / "p.gproj";
    REQUIRE(save_project(small_project("v1"), dest).has_value());
    const auto original = read_bytes(dest);

    for (const bool backup : {true, false}) {
        INFO("backup_before_save=" << backup);
        // Even a holder that shares write access must not get a half-written
        // project: no in-place fallback for .gproj.
        HeldOpen viewer(dest, /*share_write=*/true);
        REQUIRE(viewer.ok());
        auto saved =
            save_project(small_project("v2"), dest, ProjectSaveOptions{.backup_before_save = backup});
        REQUIRE_FALSE(saved.has_value());
        INFO(saved.error().message << " / " << saved.error().detail);
        REQUIRE(saved.error().message.find("open in another program") != std::string::npos);
        viewer.release();
        REQUIRE(read_bytes(dest) == original);
        REQUIRE(temp_files_in(dir.path).empty());
        REQUIRE_FALSE(fs::exists(dir.path / "p.gproj.bak"));
    }

    auto loaded = load_project(dest);
    REQUIRE(loaded.has_value());
    REQUIRE(loaded->scene.value("title", "") == "v1");

    REQUIRE(save_project(small_project("v2"), dest).has_value());
    loaded = load_project(dest);
    REQUIRE(loaded.has_value());
    REQUIRE(loaded->scene.value("title", "") == "v2");
}

TEST_CASE("review3: a briefly locked destination is retried instead of failing",
          "[review3][io][atomic][windows]") {
    const TempDir dir("transient_lock");
    const fs::path dest = dir.path / "p.bin";
    write_text(dest, "old");

    // An indexer / virus scanner grabs the file for a moment after a write.
    HeldOpen scanner(dest, /*share_write=*/false);
    REQUIRE(scanner.ok());
    std::thread releaser([&scanner] {
        std::this_thread::sleep_for(std::chrono::milliseconds(60));
        scanner.release();
    });
    const auto payload = bytes_of("new contents");
    const auto w = detail::atomic_write_file(dest, payload);
    releaser.join();
    INFO(w.detail());
    REQUIRE(w.ok());
    REQUIRE_FALSE(w.wrote_in_place);
    REQUIRE(read_bytes(dest) == payload);
    REQUIRE(temp_files_in(dir.path).empty());
}

TEST_CASE("review3: a read-only destination fails fast and is not reported as locked",
          "[review3][io][atomic][windows]") {
    const TempDir dir("read_only");
    const fs::path dest = dir.path / "ro.bin";
    write_text(dest, "old");
    REQUIRE(::SetFileAttributesW(dest.c_str(), FILE_ATTRIBUTE_READONLY) != 0);

    const auto t0 = std::chrono::steady_clock::now();
    const auto w = detail::atomic_write_file(dest, bytes_of("new"), {.allow_in_place_fallback = true});
    const auto elapsed = std::chrono::steady_clock::now() - t0;
    ::SetFileAttributesW(dest.c_str(), FILE_ATTRIBUTE_NORMAL);

    REQUIRE_FALSE(w.ok());
    REQUIRE(w.failed == detail::AtomicWriteStage::Replace);
    REQUIRE_FALSE(w.dest_locked);
    REQUIRE(read_bytes(dest) == bytes_of("old"));
    REQUIRE(temp_files_in(dir.path).empty());
    // No half-second back-off for an error that cannot go away.
    REQUIRE(elapsed < std::chrono::milliseconds(400));
}

#else  // POSIX

TEST_CASE("review3: replacing a file keeps its permission bits", "[review3][io][atomic][posix]") {
    const TempDir dir("mode");
    const fs::path dest = dir.path / "g.grd";
    JobContext job;
    REQUIRE(save_surfer_grd(small_grid(1.0), dest.string(), SurferGrdFormat::Surfer7Binary, job)
                .has_value());
    REQUIRE(::chmod(dest.c_str(), 0640) == 0);
    REQUIRE(save_surfer_grd(small_grid(2.0), dest.string(), SurferGrdFormat::Surfer7Binary, job)
                .has_value());
    struct stat st {};
    REQUIRE(::stat(dest.c_str(), &st) == 0);
    REQUIRE((st.st_mode & 0777) == 0640);
}

#endif

// =============================================================================
//  Sparse spreadsheets
// =============================================================================

TEST_CASE("review3: dense-table budget", "[review3][io][tabular]") {
    using detail::dense_cells_plausible;
    using detail::dense_table_plausible;
    constexpr std::uint64_t kCap = detail::kMaxSparseTableCells;
    static_assert(dense_cells_plausible(0, 0));
    static_assert(dense_cells_plausible(kCap, 1));
    static_assert(!dense_cells_plausible(kCap + 1, 1));
    // Well-filled sheets are never refused, however large.
    static_assert(dense_cells_plausible(1'000'000'000, 250'000'000));
    static_assert(!dense_cells_plausible(1'000'000'000, 249'999'999));
    // A full Excel sheet's bounding box for a handful of cells.
    static_assert(!dense_table_plausible(1'048'576, 16'384, 2));
    static_assert(dense_table_plausible(1'048'576, 64, 2));      // exactly the cap
    static_assert(dense_table_plausible(1'048'576, 16'384, 1'048'576ull * 16'384ull / 4));
    static_assert(dense_table_plausible(0, 16'384, 0));
    // rows * cols overflowing 64 bits is "not plausible", not a wrap-around.
    static_assert(!dense_table_plausible(std::numeric_limits<std::uint64_t>::max(), 3,
                                         std::numeric_limits<std::uint64_t>::max()));
    SUCCEED();
}

TEST_CASE("review3: XLS (BIFF) with a stray far-away cell is refused, not densified",
          "[review3][io][tabular][biff]") {
    TabularTable t;
    t.rows = {{TabularCell::from_number(1.0), TabularCell::from_number(2.0)},
              {TabularCell::from_number(3.0), TabularCell::from_number(4.0)}};
    auto encoded = write_biff8(t);
    REQUIRE(encoded.has_value());
    const auto records = biff_number_records(*encoded);
    REQUIRE(records.size() == 4);

    SECTION("unmodified stream still loads") {
        auto parsed = parse_biff(*encoded);
        REQUIRE(parsed.has_value());
        REQUIRE(parsed->row_count() == 2);
        REQUIRE(parsed->at(1, 1).number == 4.0);
    }
    SECTION("last cell moved to row 65535, column 65535: 4.3e9 cells for 4 values") {
        auto bytes = *encoded;
        set_biff_cell_position(bytes, records.back(), 0xFFFF, 0xFFFF);
        auto parsed = parse_biff(bytes);
        REQUIRE_FALSE(parsed.has_value());
        REQUIRE(parsed.error().code == ErrorCode::ParseError);
        REQUIRE(mentions_sparse(parsed.error()));
    }
    SECTION("a tall, narrow sheet stays loadable") {
        auto bytes = *encoded;
        set_biff_cell_position(bytes, records.back(), 0xFFFF, 1);
        auto parsed = parse_biff(bytes);
        REQUIRE(parsed.has_value());
        REQUIRE(parsed->row_count() == 65536);
        REQUIRE(parsed->at(65535, 1).number == 4.0);
        REQUIRE(parsed->at(0, 0).number == 1.0);
    }
}

TEST_CASE("review3: XLSX with a stray far-away cell is refused, not densified",
          "[review3][io][tabular][xlsx]") {
    const TempDir dir("xlsx_sparse");
    const fs::path path = dir.path / "book.xlsx";

    SECTION("control: the crafted package is a readable workbook") {
        write_text(path, make_xlsx("<row r=\"1\"><c r=\"A1\"><v>1</v></c><c r=\"B1\"><v>2</v></c></row>"
                                   "<row r=\"2\"><c r=\"A2\"><v>3</v></c><c r=\"B2\"><v>4</v></c></row>"));
        auto table = excel_read_file(path);
        if (!table) FAIL(table.error().message << " / " << table.error().detail);
        REQUIRE(table->row_count() == 2);
        REQUIRE(table->col_count() == 2);
        REQUIRE(table->at(1, 1).number == 4.0);
    }
    SECTION("one value in XFD1048576: 1.7e10 cells for 2 values") {
        write_text(path, make_xlsx("<row r=\"1\"><c r=\"A1\"><v>1</v></c></row>"
                                   "<row r=\"1048576\"><c r=\"XFD1048576\"><v>2</v></c></row>"));
        auto table = excel_read_file(path);
        REQUIRE_FALSE(table.has_value());
        REQUIRE(table.error().code == ErrorCode::ParseError);
        REQUIRE(mentions_sparse(table.error()));
    }
    SECTION("a wide last row over many short ones") {
        // 20,000 one-cell rows, then one cell in column XFD: 3.3e8 cells.
        std::string data;
        for (int r = 1; r <= 20000; ++r) {
            const std::string n = std::to_string(r);
            data += "<row r=\"" + n + "\"><c r=\"A" + n + "\"><v>1</v></c></row>";
        }
        data += "<row r=\"20001\"><c r=\"XFD20001\"><v>2</v></c></row>";
        write_text(path, make_xlsx(data));
        auto table = excel_read_file(path);
        REQUIRE_FALSE(table.has_value());
        REQUIRE(mentions_sparse(table.error()));
    }
    SECTION("a tall, narrow sheet stays loadable") {
        write_text(path, make_xlsx("<row r=\"1\"><c r=\"A1\"><v>1</v></c></row>"
                                   "<row r=\"100000\"><c r=\"B100000\"><v>2</v></c></row>"));
        auto table = excel_read_file(path);
        if (!table) FAIL(table.error().message << " / " << table.error().detail);
        REQUIRE(table->row_count() == 100000);
        REQUIRE(table->at(99999, 1).number == 2.0);
    }
}

TEST_CASE("review3: ODS repeat counts cannot multiply a few cells into billions",
          "[review3][io][tabular][ods]") {
    const TempDir dir("ods_sparse");
    const fs::path path = dir.path / "book.ods";
    const std::string value_cell =
        "<table:table-cell office:value-type=\"float\" office:value=\"7\"><text:p>7</text:p>"
        "</table:table-cell>";

    SECTION("control: the crafted package is a readable spreadsheet") {
        write_text(path, make_ods("<table:table-row>" + value_cell + value_cell + "</table:table-row>"
                                  "<table:table-row>" + value_cell + "</table:table-row>"));
        auto table = read_ods_sheet(path);
        if (!table) FAIL(table.error().message << " / " << table.error().detail);
        REQUIRE(table->row_count() == 2);
        REQUIRE(table->col_count() == 2);
        REQUIRE(table->at(0, 1).number == 7.0);
    }
    SECTION("one cell repeated 16384 x 1048576 times") {
        write_text(path,
                   make_ods("<table:table-row table:number-rows-repeated=\"1048576\">"
                            "<table:table-cell table:number-columns-repeated=\"16384\" "
                            "office:value-type=\"float\" office:value=\"7\"/>"
                            "</table:table-row>"));
        auto table = read_ods_sheet(path);
        REQUIRE_FALSE(table.has_value());
        REQUIRE(table.error().code == ErrorCode::ParseError);
        REQUIRE(mentions_sparse(table.error()));
    }
    SECTION("a value behind 16383 blank columns, far below the data") {
        write_text(path,
                   make_ods("<table:table-row>" + value_cell + "</table:table-row>"
                            "<table:table-row table:number-rows-repeated=\"1048000\">"
                            "<table:table-cell/></table:table-row>"
                            "<table:table-row>"
                            "<table:table-cell table:number-columns-repeated=\"16383\"/>" +
                            value_cell + "</table:table-row>"));
        auto table = read_ods_sheet(path);
        REQUIRE_FALSE(table.has_value());
        REQUIRE(mentions_sparse(table.error()));
    }
    SECTION("the blank padding LibreOffice writes is still ignored") {
        write_text(path,
                   make_ods("<table:table-row>" + value_cell +
                            "<table:table-cell table:number-columns-repeated=\"16383\"/>"
                            "</table:table-row>"
                            "<table:table-row table:number-rows-repeated=\"1048575\">"
                            "<table:table-cell table:number-columns-repeated=\"16384\"/>"
                            "</table:table-row>"));
        auto table = read_ods_sheet(path);
        if (!table) FAIL(table.error().message << " / " << table.error().detail);
        REQUIRE(table->row_count() == 1);
        REQUIRE(table->col_count() == 1);
        REQUIRE(table->at(0, 0).number == 7.0);
    }
    SECTION("a constant column filled down the whole sheet is legitimate") {
        write_text(path, make_ods("<table:table-row table:number-rows-repeated=\"200000\">" +
                                  value_cell + "</table:table-row>"));
        auto table = read_ods_sheet(path);
        if (!table) FAIL(table.error().message << " / " << table.error().detail);
        REQUIRE(table->row_count() == 200000);
        REQUIRE(table->at(199999, 0).number == 7.0);
    }
}

// =============================================================================
//  Surfer 6 extents
// =============================================================================

TEST_CASE("review3: Surfer 6 grids with non-finite extents are rejected",
          "[review3][io][surfer]") {
    JobContext job;
    const auto parse_text = [&](std::string_view text) {
        return parse_surfer_grd(
            std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(text.data()), text.size()), job);
    };

    SECTION("ASCII control") {
        auto g = parse_text("DSAA\n2 2\n0 1\n0 1\n1 4\n1 2\n3 4\n");
        REQUIRE(g.has_value());
        REQUIRE(g->geom.xmax == 1.0);
    }
    SECTION("ASCII with infinite extents") {
        for (const char* text : {"DSAA\n2 2\n0 inf\n0 1\n1 4\n1 2\n3 4\n",
                                 "DSAA\n2 2\n-inf 1\n0 1\n1 4\n1 2\n3 4\n",
                                 "DSAA\n2 2\n-inf inf\n-inf inf\n1 4\n1 2\n3 4\n",
                                 "DSAA\n2 2\n0 1\n0 infinity\n1 4\n1 2\n3 4\n",
                                 "DSAA\n2 2\n0 1\n-INF 1\n1 4\n1 2\n3 4\n",
                                 "DSAA\n2 2\n0 1e999\n0 1\n1 4\n1 2\n3 4\n",
                                 "DSAA\n2 2\n0 nan\n0 1\n1 4\n1 2\n3 4\n"}) {
            INFO(text);
            auto g = parse_text(text);
            REQUIRE_FALSE(g.has_value());
            REQUIRE(g.error().code == ErrorCode::ParseError);
        }
    }
    SECTION("binary") {
        const auto make = [](double xmin, double xmax, double ymin, double ymax) {
            std::vector<uint8_t> b = {'D', 'S', 'B', 'B'};
            put<int16_t>(b, 2);
            put<int16_t>(b, 2);
            put<double>(b, xmin);
            put<double>(b, xmax);
            put<double>(b, ymin);
            put<double>(b, ymax);
            put<double>(b, 1.0);
            put<double>(b, 4.0);
            for (const float v : {1.0f, 2.0f, 3.0f, 4.0f}) put<float>(b, v);
            return b;
        };
        const double inf = std::numeric_limits<double>::infinity();
        const auto parse = [&](const std::vector<uint8_t>& b) {
            return parse_surfer_grd(std::span<const uint8_t>(b.data(), b.size()), job);
        };
        REQUIRE(parse(make(0.0, 1.0, 0.0, 1.0)).has_value());
        for (const auto& b : {make(0.0, inf, 0.0, 1.0), make(-inf, 1.0, 0.0, 1.0),
                              make(0.0, 1.0, 0.0, inf), make(0.0, 1.0, -inf, 1.0),
                              make(-inf, inf, -inf, inf),
                              make(0.0, std::numeric_limits<double>::quiet_NaN(), 0.0, 1.0)}) {
            auto g = parse(b);
            REQUIRE_FALSE(g.has_value());
            REQUIRE(g.error().code == ErrorCode::ParseError);
        }
    }
}

// =============================================================================
//  Locale independence
// =============================================================================

TEST_CASE("review3: USGS DEM output does not depend on the C locale", "[review3][io][locale]") {
    const TempDir dir("dem_locale");
    Grid2D g;
    g.geom = GridGeometry{3, 4, 500000.5, 500090.5, 4100000.25, 4100060.25};
    g.z = {101.5, 102.25, 103.125, 104.0,  105.5, 106.75,
           107.0, 108.5,  109.25,  110.75, 111.5, 112.125};
    JobContext job;

    const fs::path in_c = dir.path / "c.dem";
    auto saved = save_grid(g, in_c, GridFormat::UsgsDem, job);
    if (!saved) SKIP("USGS DEM writer unavailable: " << saved.error().message);
    const auto reference = read_bytes(in_c);
    REQUIRE_FALSE(reference.empty());

    const fs::path in_comma = dir.path / "comma.dem";
    {
        const CommaDecimalLocale comma;
        if (!comma.ok()) SKIP("no comma-decimal locale installed");
        REQUIRE(save_grid(g, in_comma, GridFormat::UsgsDem, job).has_value());
        // Reading back under the same locale must work too.
        auto back = load_grid(in_comma, job);
        if (!back) FAIL(back.error().message << " / " << back.error().detail);
        REQUIRE(back->geom.rows == g.geom.rows);
        REQUIRE(back->geom.cols == g.geom.cols);
    }
    REQUIRE(read_bytes(in_comma) == reference);
}

// =============================================================================
//  Buffer sizing helpers
// =============================================================================

TEST_CASE("review3: a ZIP member is pre-allocated only when the archive backs its size",
          "[review3][io][zip]") {
    using detail::zip_initial_buffer_size;
    constexpr std::uint64_t kMiB = 1024ull * 1024ull;
    constexpr std::uint64_t kReserve = detail::kZipInitialReserve;
    // Small members: always the announced size.
    static_assert(zip_initial_buffer_size(0, false, 0, 0) == 0);
    static_assert(zip_initial_buffer_size(kReserve, false, 0, 0) == kReserve);
    // A 1 GiB grid stored / compressed 4x in a 300 MiB project: one allocation.
    static_assert(zip_initial_buffer_size(1024 * kMiB, true, 1024 * kMiB, 1100 * kMiB) == 1024 * kMiB);
    static_assert(zip_initial_buffer_size(1024 * kMiB, true, 256 * kMiB, 300 * kMiB) == 1024 * kMiB);
    static_assert(zip_initial_buffer_size(1024 * kMiB, true, 64 * kMiB, 70 * kMiB) == 1024 * kMiB);
    // A header that lies (1 GiB from 1 KiB): grow with the bytes really inflated.
    static_assert(zip_initial_buffer_size(1024 * kMiB, true, 1024, 4096) == kReserve);
    static_assert(zip_initial_buffer_size(1024 * kMiB, true, 63 * kMiB, 70 * kMiB) == kReserve);
    // Compressed size unknown, larger than the archive, or archive size unknown.
    static_assert(zip_initial_buffer_size(1024 * kMiB, false, 1024 * kMiB, 1100 * kMiB) == kReserve);
    static_assert(zip_initial_buffer_size(1024 * kMiB, true, 1024 * kMiB, 10 * kMiB) == kReserve);
    static_assert(zip_initial_buffer_size(1024 * kMiB, true, 1024 * kMiB, 0) == kReserve);
    SUCCEED();
}

TEST_CASE("review3: StreamSizeProbe measures once and then only reads the position",
          "[review3][io][stream]") {
    std::istringstream in(std::string(100, 'x'));
    char buf[64];
    in.read(buf, 10);
    const detail::StreamSizeProbe probe(in);
    REQUIRE(probe.total() == 100);
    REQUIRE(in.tellg() == std::streampos(10));  // construction does not move the stream
    REQUIRE(probe.remaining(in) == 90);
    in.read(buf, 50);
    REQUIRE(probe.remaining(in) == 40);
    REQUIRE(in.tellg() == std::streampos(60));
    in.read(buf, 40);
    REQUIRE(probe.remaining(in) == 0);
    in.read(buf, 1);  // EOF: the stream is failed now
    REQUIRE(probe.remaining(in) == 0);

    std::istringstream empty;
    const detail::StreamSizeProbe none(empty);
    REQUIRE(none.total() == 0);
    REQUIRE(none.remaining(empty) == 0);
}

TEST_CASE("review3: GSB files with many features round-trip and truncation is detected",
          "[review3][io][vector][gsb]") {
    const TempDir dir("gsb");
    const fs::path path = dir.path / "many.gsb";
    VectorDataset ds;
    ds.format = VectorFormat::Gsb;
    constexpr int kFeatures = 3000;
    for (int i = 0; i < kFeatures; ++i) {
        VectorFeature f;
        f.id = "feature-" + std::to_string(i);
        f.layer = (i % 2 == 0) ? "even" : "odd";
        f.kind = VectorGeomKind::Polyline;
        for (int k = 0; k < 2 + i % 5; ++k) {
            f.vertices.push_back(VectorVertex{double(i) + 0.25 * k, double(k) - 0.5 * i, 0.0});
        }
        ds.features.push_back(std::move(f));
    }
    REQUIRE(write_vector_file(path, ds, VectorWriteOptions{.format = VectorFormat::Gsb}).has_value());

    auto back = read_vector_file(path, VectorFormat::Gsb);
    if (!back) FAIL(back.error().message << " / " << back.error().detail);
    REQUIRE(back->features.size() == static_cast<size_t>(kFeatures));
    for (const int i : {0, 1, 1499, kFeatures - 1}) {
        const auto& got = back->features[static_cast<size_t>(i)];
        const auto& want = ds.features[static_cast<size_t>(i)];
        REQUIRE(got.id == want.id);
        REQUIRE(got.layer == want.layer);
        REQUIRE(got.vertices.size() == want.vertices.size());
        REQUIRE(got.vertices.back().x == want.vertices.back().x);
        REQUIRE(got.vertices.back().y == want.vertices.back().y);
    }

    // Every truncation point is an error, never a crash or a huge allocation.
    const auto bytes = read_bytes(path);
    REQUIRE(bytes.size() > 4096);
    const fs::path cut = dir.path / "cut.gsb";
    for (const size_t keep : {bytes.size() - 1, bytes.size() - 9, bytes.size() / 2, size_t{97},
                              size_t{45}, size_t{12}}) {
        INFO("keep " << keep << " of " << bytes.size());
        write_bytes(cut, std::span<const uint8_t>(bytes.data(), keep));
        REQUIRE_FALSE(read_vector_file(cut, VectorFormat::Gsb).has_value());
    }
}
