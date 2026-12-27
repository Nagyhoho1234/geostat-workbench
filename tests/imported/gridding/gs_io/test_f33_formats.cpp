// =============================================================================
//  tests/gs_io/test_f33_formats.cpp — F-33 Regression Tests (Missing Doc 04 Formats)
//  Covers:
//    * OLE2 CFBF .xls (FAT & MiniFAT) + UTF-16LE SST + CONTINUE + rich/phonetic
//      runs + FORMULA/STRING/BOOLERR + excel_list_sheets()
//    * OpenDocument Spreadsheet (.ods) multi-sheet read/write + repeated cols
//    * GeoPackage (.gpkg) multi-geometry read/write + attributes + CRS
//    * Real Golden Software Boundary (.gsb "GSB\0") + polygon holes + legacy "GSB2"
//    * KML/KMZ XML escaping, <innerBoundaryIs>, <ExtendedData>, <MultiGeometry>
//    * DXF CIRCLE/ARC/ELLIPSE/TEXT/MTEXT/3DFACE, bulge 42, holes, XDATA,
//      and Export Contours .gsr2 sidecar (DXF & 3D SHP)
//    * Binary little-endian PLY + extra vertex properties
//    * OGR GPX multi-layer (waypoints/routes/tracks)
//    * Geosoft Binary .grd (512-byte header), CPS-3 ASCII, SRTM .hgt (1201x1201)
//    * Native VTK (RECTILINEAR_GRID / STRUCTURED_POINTS / STRUCTURED_GRID),
//      STL (binary grid + mesh), and RAW (companion .hdr + load_raw_grid) readers
//    * TGA, PNM (PPM/PGM 8 & 16-bit), Sun Raster (.ras), SGI RGB (.rgb) writers
//      + Gray8 / Gray16 / Gray32F grayscale export modes
//    * AutoCAD / Surfer .PAT fill-pattern codec (parse_pat / serialize_pat)
// =============================================================================

#include "excel_codec.hpp"
#include "gdal_grids.hpp"
#include "raster_export.hpp"
#include "style_codecs.hpp"
#include "tabular_text.hpp"
#include "vector_codecs.hpp"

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

#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>
#include <cstddef>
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
                 (std::string("gs_f33_") + tag + "_" + std::to_string(stamp) + "_" +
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

void write_binary(const fs::path& p, const std::vector<uint8_t>& bytes) {
    std::ofstream ofs(p, std::ios::binary | std::ios::trunc);
    ofs.write(reinterpret_cast<const char*>(bytes.data()),
              static_cast<std::streamsize>(bytes.size()));
}

void write_text(const fs::path& p, const std::string& text) {
    std::ofstream ofs(p, std::ios::binary | std::ios::trunc);
    ofs.write(text.data(), static_cast<std::streamsize>(text.size()));
}

void put_u16_le(std::vector<uint8_t>& buf, uint16_t v) {
    buf.push_back(static_cast<uint8_t>(v & 0xFFu));
    buf.push_back(static_cast<uint8_t>((v >> 8) & 0xFFu));
}

void put_u32_le(std::vector<uint8_t>& buf, uint32_t v) {
    buf.push_back(static_cast<uint8_t>(v & 0xFFu));
    buf.push_back(static_cast<uint8_t>((v >> 8) & 0xFFu));
    buf.push_back(static_cast<uint8_t>((v >> 16) & 0xFFu));
    buf.push_back(static_cast<uint8_t>((v >> 24) & 0xFFu));
}

void set_u16_le(std::vector<uint8_t>& buf, std::size_t off, uint16_t v) {
    buf[off + 0] = static_cast<uint8_t>(v & 0xFFu);
    buf[off + 1] = static_cast<uint8_t>((v >> 8) & 0xFFu);
}

void set_u32_le(std::vector<uint8_t>& buf, std::size_t off, uint32_t v) {
    buf[off + 0] = static_cast<uint8_t>(v & 0xFFu);
    buf[off + 1] = static_cast<uint8_t>((v >> 8) & 0xFFu);
    buf[off + 2] = static_cast<uint8_t>((v >> 16) & 0xFFu);
    buf[off + 3] = static_cast<uint8_t>((v >> 24) & 0xFFu);
}

void append_biff_rec(std::vector<uint8_t>& out, uint16_t op, const std::vector<uint8_t>& payload) {
    put_u16_le(out, op);
    put_u16_le(out, static_cast<uint16_t>(payload.size()));
    out.insert(out.end(), payload.begin(), payload.end());
}

// Wraps a BIFF Workbook stream into a valid v3 (512-byte sector) OLE2 CFBF container.
// When `use_minifat` is true and stream < 4096 bytes, stores Workbook in MiniStream + MiniFAT.
std::vector<uint8_t> build_ole2_cfbf(const std::vector<uint8_t>& workbook_stream,
                                     bool use_minifat = false) {
    constexpr std::size_t kSec = 512;
    constexpr uint32_t kEnd = 0xFFFFFFFEu;
    constexpr uint32_t kFree = 0xFFFFFFFFu;
    constexpr uint32_t kFat = 0xFFFFFFFDu;

    auto write_dir_name = [](uint8_t* ent, const std::string& ascii_name) {
        for (std::size_t i = 0; i < ascii_name.size(); ++i) {
            ent[i * 2] = static_cast<uint8_t>(ascii_name[i]);
            ent[i * 2 + 1] = 0;
        }
        ent[ascii_name.size() * 2] = 0;
        ent[ascii_name.size() * 2 + 1] = 0;
        const uint16_t byte_len = static_cast<uint16_t>((ascii_name.size() + 1) * 2);
        ent[64] = static_cast<uint8_t>(byte_len & 0xFFu);
        ent[65] = static_cast<uint8_t>((byte_len >> 8) & 0xFFu);
    };

    const bool mini = use_minifat && workbook_stream.size() < 4096;
    const uint32_t wb_sectors = static_cast<uint32_t>((workbook_stream.size() + kSec - 1) / kSec);

    // Sector layout:
    //   0: FAT sector
    //   1: Directory sector
    //   if !mini: 2 .. 2+wb_sectors-1 = Workbook stream
    //   if  mini: 2 = MiniFAT sector, 3 .. 3+wb_sectors-1 = Root MiniStream containing Workbook
    const uint32_t minifat_sec = mini ? 2u : kEnd;
    const uint32_t data_start = mini ? 3u : 2u;
    const uint32_t total_secs = data_start + wb_sectors;

    std::vector<uint8_t> file((total_secs + 1) * kSec, 0);

    // Header (512 bytes)
    static constexpr uint8_t kSig[8] = {0xD0, 0xCF, 0x11, 0xE0, 0xA1, 0xB1, 0x1A, 0xE1};
    std::memcpy(file.data(), kSig, 8);
    set_u16_le(file, 24, 0x003Eu);
    set_u16_le(file, 26, 0x0003u);  // minor
    set_u16_le(file, 28, 0x0003u);  // major v3
    set_u16_le(file, 30, 9u);       // 512B sectors
    set_u16_le(file, 32, 6u);       // 64B mini sectors
    set_u32_le(file, 44, 1u);       // 1 FAT sector
    set_u32_le(file, 48, 1u);       // first dir sector = 1
    set_u32_le(file, 56, 4096u);    // mini cutoff = 4096
    set_u32_le(file, 60, mini ? minifat_sec : kEnd);
    set_u32_le(file, 64, mini ? 1u : 0u);
    set_u32_le(file, 68, kEnd);     // no extra DIFAT
    set_u32_le(file, 72, 0u);
    for (std::size_t i = 0; i < 109; ++i) {
        set_u32_le(file, 76 + i * 4, (i == 0) ? 0u : kFree);
    }

    // Sector 0: FAT
    const std::size_t fat_off = 1 * kSec;
    for (std::size_t i = 0; i < 128; ++i) set_u32_le(file, fat_off + i * 4, kFree);
    set_u32_le(file, fat_off + 0 * 4, kFat);
    set_u32_le(file, fat_off + 1 * 4, kEnd);  // directory
    if (mini) set_u32_le(file, fat_off + 2 * 4, kEnd);  // minifat
    for (uint32_t s = 0; s < wb_sectors; ++s) {
        const uint32_t cur = data_start + s;
        const uint32_t nxt = (s + 1 < wb_sectors) ? (cur + 1) : kEnd;
        set_u32_le(file, fat_off + cur * 4, nxt);
    }

    // Sector 1: Directory (Entry 0 = Root Entry, Entry 1 = Workbook)
    const std::size_t dir_off = 2 * kSec;
    uint8_t* root = file.data() + dir_off;
    write_dir_name(root, "Root Entry");
    root[66] = 5;  // Root Storage
    set_u32_le(file, dir_off + 116, mini ? data_start : kEnd);
    set_u32_le(file, dir_off + 120, mini ? static_cast<uint32_t>(wb_sectors * kSec) : 0u);

    uint8_t* wb = file.data() + dir_off + 128;
    write_dir_name(wb, "Workbook");
    wb[66] = 2;  // Stream
    set_u32_le(file, dir_off + 128 + 116, mini ? 0u : data_start);
    set_u32_le(file, dir_off + 128 + 120, static_cast<uint32_t>(workbook_stream.size()));

    // Optional MiniFAT sector
    if (mini) {
        const std::size_t mf_off = (minifat_sec + 1) * kSec;
        for (std::size_t i = 0; i < 128; ++i) set_u32_le(file, mf_off + i * 4, kFree);
        const uint32_t n_mini = static_cast<uint32_t>((workbook_stream.size() + 63) / 64);
        for (uint32_t m = 0; m < n_mini; ++m) {
            set_u32_le(file, mf_off + m * 4, (m + 1 < n_mini) ? (m + 1) : kEnd);
        }
    }

    // Workbook payload
    const std::size_t data_off = (data_start + 1) * kSec;
    std::memcpy(file.data() + data_off, workbook_stream.data(), workbook_stream.size());
    return file;
}

}  // namespace

// =============================================================================
//  1. OLE2 CFBF .xls + UTF-16LE SST + CONTINUE + FORMULA/STRING/BOOLERR
// =============================================================================

TEST_CASE("F-33: OLE2 CFBF .xls (FAT & MiniFAT), UTF-16LE SST + CONTINUE, FORMULA/STRING/BOOLERR & list_sheets",
          "[f33][io][xls][ole2]") {
    const fs::path dir = make_temp_dir("xls_cfbf");

    // Build a realistic multi-sheet BIFF8 Workbook stream:
    //   * Workbook Globals (BOF 0x0005, 2 BOUNDSHEETs, SST + CONTINUE with
    //     UTF-16LE + rich-text + phonetic runs, EOF)
    //   * Sheet 0 ("Samples"): LABELSST (UTF-16LE across CONTINUE), NUMBER,
    //     FORMULA (numeric), FORMULA (string) + STRING, BOOLERR (bool & #DIV/0!)
    //   * Sheet 1 ("HiddenMeta", hidden=true): LABELSST
    std::vector<uint8_t> wb;
    {
        std::vector<uint8_t> bof(16, 0);
        set_u16_le(bof, 0, 0x0600);  // BIFF8
        set_u16_le(bof, 2, 0x0005);  // Workbook Globals
        append_biff_rec(wb, 0x0809, bof);
    }

    // Placeholders for 2 BOUNDSHEET records (we patch bof_offset after globals EOF)
    const std::size_t bs0_off_pos = wb.size() + 4;
    {
        std::vector<uint8_t> p;
        put_u32_le(p, 0);        // bof_offset placeholder
        put_u16_le(p, 0x0000);   // visible worksheet
        p.push_back(7);          // cch = 7 ("Samples")
        p.push_back(0);          // Latin-1
        const char* nm = "Samples";
        p.insert(p.end(), nm, nm + 7);
        append_biff_rec(wb, 0x0085, p);
    }
    const std::size_t bs1_off_pos = wb.size() + 4;
    {
        std::vector<uint8_t> p;
        put_u32_le(p, 0);        // bof_offset placeholder
        put_u16_le(p, 0x0001);   // hidden worksheet
        p.push_back(10);         // cch = 10 ("HiddenMeta")
        p.push_back(0);          // Latin-1
        const char* nm = "HiddenMeta";
        p.insert(p.end(), nm, nm + 10);
        append_biff_rec(wb, 0x0085, p);
    }

    // SST (0x00FC) + CONTINUE (0x003C):
    //   Entry 0: "Caf\u00E9 \u03A9" (6 chars: starts compressed "Caf" in SST,
    //            continues in CONTINUE as UTF-16LE "\u00E9 \u03A9", plus 1 rich-text run (4B)
    //            and 3B phonetic run!)
    //   Entry 1: "SecretSheetVal" (compressed Latin-1, starts inside CONTINUE!)
    {
        std::vector<uint8_t> sst;
        put_u32_le(sst, 2);  // total refs
        put_u32_le(sst, 2);  // unique count = 2
        // String 0 header: cch=6, flags=0x0C (compressed + rich_text 0x08 + phonetic 0x04)
        put_u16_le(sst, 6);
        sst.push_back(0x0Cu);
        put_u16_le(sst, 1);  // 1 rich-text run (4 bytes after chars)
        put_u32_le(sst, 3);  // 3 bytes phonetic extension
        // First 3 chars ("Caf") in SST payload
        sst.push_back('C'); sst.push_back('a'); sst.push_back('f');
        append_biff_rec(wb, 0x00FC, sst);

        // CONTINUE record: starts with 1-byte continuation flag = 0x01 (UTF-16LE!)
        std::vector<uint8_t> cont;
        cont.push_back(0x01u);  // switch to UTF-16LE mid-string
        put_u16_le(cont, 0x00E9u);  // 'é'
        put_u16_le(cont, 0x0020u);  // ' '
        put_u16_le(cont, 0x03A9u);  // 'Ω'
        // 4 bytes rich-text formatting run + 3 bytes phonetic payload (must be skipped!)
        cont.insert(cont.end(), {0x01, 0x00, 0x02, 0x00, 0xAA, 0xBB, 0xCC});
        // String 1 ("SecretSheetVal") immediately follows in same CONTINUE
        const std::string s1 = "SecretSheetVal";
        put_u16_le(cont, static_cast<uint16_t>(s1.size()));
        cont.push_back(0x00u);  // compressed
        cont.insert(cont.end(), s1.begin(), s1.end());
        append_biff_rec(wb, 0x003C, cont);
    }

    // Pad globals stream slightly to test > 4096-byte regular FAT in one variant
    append_biff_rec(wb, 0x000A, {});  // Globals EOF

    // Sheet 0 ("Samples")
    const uint32_t s0_bof_off = static_cast<uint32_t>(wb.size());
    set_u32_le(wb, bs0_off_pos, s0_bof_off);
    {
        std::vector<uint8_t> bof(16, 0);
        set_u16_le(bof, 0, 0x0600);
        set_u16_le(bof, 2, 0x0010);  // Worksheet
        append_biff_rec(wb, 0x0809, bof);
    }
    // (0,0): LABELSST idx 0 -> "Café Ω"
    {
        std::vector<uint8_t> p;
        put_u16_le(p, 0); put_u16_le(p, 0); put_u16_le(p, 0); put_u32_le(p, 0);
        append_biff_rec(wb, 0x00FD, p);
    }
    // (0,1): FORMULA numeric result = 42.5
    {
        std::vector<uint8_t> p(20, 0);
        set_u16_le(p, 0, 0); set_u16_le(p, 2, 1); set_u16_le(p, 4, 0);
        double v = 42.5;
        std::memcpy(p.data() + 6, &v, 8);
        append_biff_rec(wb, 0x0006, p);
    }
    // (1,0): FORMULA string marker + STRING ("ComputedOK")
    {
        std::vector<uint8_t> p(20, 0);
        set_u16_le(p, 0, 1); set_u16_le(p, 2, 0); set_u16_le(p, 4, 0);
        p[6] = 0x00; p[12] = 0xFF; p[13] = 0xFF;
        append_biff_rec(wb, 0x0006, p);

        std::vector<uint8_t> sp;
        const std::string res = "ComputedOK";
        put_u16_le(sp, static_cast<uint16_t>(res.size()));
        sp.push_back(0x00);
        sp.insert(sp.end(), res.begin(), res.end());
        append_biff_rec(wb, 0x0207, sp);
    }
    // (1,1): BOOLERR boolean true
    {
        std::vector<uint8_t> p;
        put_u16_le(p, 1); put_u16_le(p, 1); put_u16_le(p, 0);
        p.push_back(1); p.push_back(0);
        append_biff_rec(wb, 0x0205, p);
    }
    // (1,2): BOOLERR error #DIV/0! (0x07)
    {
        std::vector<uint8_t> p;
        put_u16_le(p, 1); put_u16_le(p, 2); put_u16_le(p, 0);
        p.push_back(0x07); p.push_back(1);
        append_biff_rec(wb, 0x0205, p);
    }
    append_biff_rec(wb, 0x000A, {});  // Sheet 0 EOF

    // Sheet 1 ("HiddenMeta")
    const uint32_t s1_bof_off = static_cast<uint32_t>(wb.size());
    set_u32_le(wb, bs1_off_pos, s1_bof_off);
    {
        std::vector<uint8_t> bof(16, 0);
        set_u16_le(bof, 0, 0x0600);
        set_u16_le(bof, 2, 0x0010);
        append_biff_rec(wb, 0x0809, bof);
    }
    {
        std::vector<uint8_t> p;
        put_u16_le(p, 0); put_u16_le(p, 0); put_u16_le(p, 0); put_u32_le(p, 1);
        append_biff_rec(wb, 0x00FD, p);
    }
    append_biff_rec(wb, 0x000A, {});  // Sheet 1 EOF

    // Test both MiniFAT (< 4096 B) and regular FAT (>= 4096 B) OLE2 containers!
    for (bool use_mini : {true, false}) {
        std::vector<uint8_t> stream = wb;
        if (!use_mini && stream.size() < 4200) {
            stream.resize(4200, 0);  // force regular FAT sector chain
        }
        const fs::path xls = dir / (use_mini ? "mini.xls" : "fat.xls");
        write_binary(xls, build_ole2_cfbf(stream, use_mini));

        auto sheets = excel_list_sheets(xls);
        REQUIRE(sheets.has_value());
        REQUIRE(sheets->size() == 2);
        REQUIRE(sheets->at(0).name == "Samples");
        REQUIRE_FALSE(sheets->at(0).hidden);
        REQUIRE(sheets->at(1).name == "HiddenMeta");
        REQUIRE(sheets->at(1).hidden);

        ExcelImportOptions o0;
        o0.sheet = "Samples";
        auto t0 = excel_read_sheet(xls, o0);
        REQUIRE(t0.has_value());
        REQUIRE(t0->row_count() == 2);
        REQUIRE(t0->at(0, 0).is_text());
        REQUIRE(t0->at(0, 0).text == "Caf\xC3\xA9 \xCE\xA9");
        REQUIRE(t0->at(0, 1).is_number());
        REQUIRE(t0->at(0, 1).number == Approx(42.5));
        REQUIRE(t0->at(1, 0).is_text());
        REQUIRE(t0->at(1, 0).text == "ComputedOK");
        REQUIRE(t0->at(1, 1).is_number());
        REQUIRE(t0->at(1, 1).number == Approx(1.0));
        REQUIRE(t0->at(1, 2).is_text());
        REQUIRE(t0->at(1, 2).text == "#DIV/0!");

        ExcelImportOptions o1;
        o1.sheet = "HiddenMeta";
        auto t1 = excel_read_sheet(xls, o1);
        REQUIRE(t1.has_value());
        REQUIRE(t1->at(0, 0).text == "SecretSheetVal");
    }

    fs::remove_all(dir);
}

// =============================================================================
//  2. OpenDocument Spreadsheet (.ods) Multi-Sheet Read / Write
// =============================================================================

TEST_CASE("F-33: OpenDocument (.ods) multi-sheet read/write & repeated columns",
          "[f33][io][ods]") {
#if defined(GS_IO_HAS_LIBZIP) && GS_IO_HAS_LIBZIP
    const fs::path dir = make_temp_dir("ods");
    const fs::path ods = dir / "workbook.ods";

    const double obs_date = gs::mathtext::civil_to_serial({2026, 5, 20, 0, 0, 0, 0}).value();
    TabularTable s1;
    s1.headers = {"Station", "Elevation", "Blank1", "Blank2", "Date"};
    s1.rows = {
        {TabularCell::from_text("BH-01 & <North>"), TabularCell::from_number(1234.5),
         TabularCell::blank(), TabularCell::blank(), TabularCell::from_datetime(obs_date)},
        {TabularCell::from_text("Line1\nLine2"), TabularCell::from_number(-98.25),
         TabularCell::blank(), TabularCell::from_number(7.0), TabularCell::blank()},
    };
    TabularTable s2;
    s2.rows = {{TabularCell::from_text("SecondTab"), TabularCell::from_number(99.0)}};

    std::vector<ExcelNamedTable> wb{{"Survey", s1}, {"Summary", s2}};
    REQUIRE(write_ods_workbook(ods, wb, true).has_value());
    REQUIRE(excel_format_from_path(ods) == ExcelFormat::Ods);

    // Verify ODF mimetype & manifest exist in ZIP
    auto mime = excel_read_part(ods, "mimetype");
    REQUIRE(mime.has_value());
    REQUIRE(*mime == "application/vnd.oasis.opendocument.spreadsheet");
    auto manifest = excel_read_part(ods, "META-INF/manifest.xml");
    REQUIRE(manifest.has_value());
    REQUIRE(manifest->find("content.xml") != std::string::npos);

    // List sheets
    auto list = excel_list_sheets(ods);
    REQUIRE(list.has_value());
    REQUIRE(list->size() == 2);
    REQUIRE(list->at(0).name == "Survey");
    REQUIRE(list->at(1).name == "Summary");

    // Read sheet 1 with headers (exercises table:number-columns-repeated for blanks)
    ExcelImportOptions o1;
    o1.sheet = "Survey";
    o1.first_row_headers = true;
    auto r1 = excel_read_sheet(ods, o1);
    REQUIRE(r1.has_value());
    REQUIRE(r1->headers.size() == 5);
    REQUIRE(r1->headers[0] == "Station");
    REQUIRE(r1->headers[4] == "Date");
    REQUIRE(r1->row_count() == 2);
    REQUIRE(r1->at(0, 0).text == "BH-01 & <North>");
    REQUIRE(r1->at(0, 1).number == Approx(1234.5));
    REQUIRE(r1->at(0, 2).is_blank());
    REQUIRE(r1->at(0, 3).is_blank());
    REQUIRE(r1->at(0, 4).is_datetime());
    REQUIRE(r1->at(0, 4).number == Approx(obs_date).margin(1e-9));
    REQUIRE(r1->at(1, 0).text == "Line1\nLine2");
    REQUIRE(r1->at(1, 3).number == Approx(7.0));

    // Read sheet 2 via read_ods_sheet
    ExcelImportOptions o2;
    o2.sheet = "Summary";
    auto r2 = read_ods_sheet(ods, o2);
    REQUIRE(r2.has_value());
    REQUIRE(r2->at(0, 0).text == "SecondTab");
    REQUIRE(r2->at(0, 1).number == Approx(99.0));

    // Single-sheet write_ods_sheet convenience API
    const fs::path single_ods = dir / "single.ods";
    ExcelWriteOptions swo;
    swo.sheet_name = "OnlySheet";
    REQUIRE(write_ods_sheet(single_ods, s2, swo).has_value());
    auto rs = read_ods_sheet(single_ods);
    REQUIRE(rs.has_value());
    REQUIRE(rs->at(0, 1).number == Approx(99.0));

    fs::remove_all(dir);
#endif
}

// =============================================================================
//  3. GeoPackage (.gpkg), Real .gsb & Legacy GSB2, KML/KMZ, DXF, PLY, GPX
// =============================================================================

TEST_CASE("F-33: GeoPackage (.gpkg) multi-geometry read/write with CRS and attributes",
          "[f33][io][gpkg]") {
#if defined(GS_IO_HAS_GDAL) && GS_IO_HAS_GDAL
    const fs::path dir = make_temp_dir("gpkg");
    const fs::path gpkg = dir / "survey.gpkg";
    REQUIRE(detect_vector_format(gpkg) == VectorFormat::GeoPackage);

    VectorDataset ds;
    ds.name = "survey";
    ds.crs = gs::crs::sidecar_from_epsg(32613).value();

    VectorFeature pt;
    pt.kind = VectorGeomKind::Point;
    pt.has_z = true;
    pt.vertices = {{500100.0, 4400100.0, 1500.5}};
    pt.set_attr("NAME", std::string("Well_1"));
    pt.set_attr("DEPTH", 250.25);
    ds.features.push_back(pt);

    VectorFeature ln;
    ln.kind = VectorGeomKind::Polyline;
    ln.has_z = true;
    ln.vertices = {{500000.0, 4400000.0, 100.0}, {500500.0, 4400500.0, 200.0}};
    ln.set_attr("NAME", std::string("Fault_A"));
    ln.set_attr("DEPTH", 0.0);
    ds.features.push_back(ln);

    VectorFeature pg;
    pg.kind = VectorGeomKind::Polygon;
    pg.has_z = true;
    pg.vertices = {{500000.0, 4400000.0, 10.0}, {501000.0, 4400000.0, 10.0},
                   {501000.0, 4401000.0, 10.0}, {500000.0, 4401000.0, 10.0}};
    pg.holes = {{{500200.0, 4400200.0, 10.0}, {500400.0, 4400200.0, 10.0},
                 {500400.0, 4400400.0, 10.0}, {500200.0, 4400400.0, 10.0}}};
    pg.set_attr("NAME", std::string("Lease_1"));
    ds.features.push_back(pg);

    REQUIRE(write_vector_file(gpkg, ds).has_value());
    auto back = read_vector_file(gpkg);
    REQUIRE(back.has_value());
    REQUIRE(back->features.size() == 3);
    REQUIRE(back->crs.has_value());
    REQUIRE(back->crs->epsg == 32613);

    bool found_hole = false, found_well = false;
    for (const auto& f : back->features) {
        if (f.kind == VectorGeomKind::Point && f.attr_string("NAME") == "Well_1") {
            found_well = true;
            REQUIRE(f.attr_double("DEPTH").value() == Approx(250.25));
            REQUIRE(f.vertices[0].z == Approx(1500.5));
        }
        if (f.kind == VectorGeomKind::Polygon && f.holes.size() == 1) {
            found_hole = true;
        }
    }
    REQUIRE(found_well);
    REQUIRE(found_hole);

    fs::remove_all(dir);
#endif
}

TEST_CASE("F-33: Real Golden Software Boundary (.gsb) with holes + legacy GSB2 compatibility",
          "[f33][io][gsb]") {
    const fs::path dir = make_temp_dir("gsb");
    const fs::path gsb = dir / "real.gsb";

    VectorDataset ds;
    ds.name = "boundary";
    VectorFeature poly;
    poly.id = "IslandZone";
    poly.layer = "WATER";
    poly.kind = VectorGeomKind::Polygon;
    poly.has_z = true;
    poly.vertices = {{0.0, 0.0, 5.0}, {20.0, 0.0, 5.0}, {20.0, 20.0, 5.0}, {0.0, 20.0, 5.0}};
    poly.holes = {{{5.0, 5.0, 5.0}, {10.0, 5.0, 5.0}, {10.0, 10.0, 5.0}, {5.0, 10.0, 5.0}}};
    ds.features.push_back(poly);

    REQUIRE(write_vector_file(gsb, ds).has_value());
    const auto raw = read_binary(gsb);
    REQUIRE(raw.size() > 44);
    REQUIRE(raw[0] == 'G');
    REQUIRE(raw[1] == 'S');
    REQUIRE(raw[2] == 'B');
    REQUIRE(raw[3] == 0);

    auto back = read_vector_file(gsb);
    REQUIRE(back.has_value());
    REQUIRE(back->features.size() == 1);
    REQUIRE(back->features[0].id == "IslandZone");
    REQUIRE(back->features[0].layer == "WATER");
    REQUIRE(back->features[0].kind == VectorGeomKind::Polygon);
    REQUIRE(back->features[0].has_z);
    REQUIRE(back->features[0].vertices.size() == 4);
    REQUIRE(back->features[0].holes.size() == 1);
    REQUIRE(back->features[0].holes[0].size() == 4);
    REQUIRE(back->features[0].holes[0][2].x == Approx(10.0));
    REQUIRE(back->features[0].holes[0][2].z == Approx(5.0));

    // Legacy "GSB2" backward compatibility
    const fs::path legacy_gsb = dir / "legacy.gsb";
    {
        std::ofstream ofs(legacy_gsb, std::ios::binary);
        const char magic[4] = {'G', 'S', 'B', '2'};
        const uint32_t cnt = 1;
        const uint8_t kind = 1;  // Polyline
        const uint8_t hz = 0;
        const std::string id = "OldLine";
        const uint32_t idlen = static_cast<uint32_t>(id.size());
        const uint32_t nv = 2;
        const double pts[4] = {1.0, 2.0, 3.0, 4.0};
        ofs.write(magic, 4);
        ofs.write(reinterpret_cast<const char*>(&cnt), 4);
        ofs.write(reinterpret_cast<const char*>(&kind), 1);
        ofs.write(reinterpret_cast<const char*>(&hz), 1);
        ofs.write(reinterpret_cast<const char*>(&idlen), 4);
        ofs.write(id.data(), idlen);
        ofs.write(reinterpret_cast<const char*>(&nv), 4);
        ofs.write(reinterpret_cast<const char*>(pts), sizeof(pts));
    }
    auto from_legacy = read_vector_file(legacy_gsb);
    REQUIRE(from_legacy.has_value());
    REQUIRE(from_legacy->features.size() == 1);
    REQUIRE(from_legacy->features[0].id == "OldLine");
    REQUIRE(from_legacy->features[0].vertices[1].x == Approx(3.0));

    fs::remove_all(dir);
}

TEST_CASE("F-33: KML/KMZ XML escaping, polygon holes, ExtendedData & MultiGeometry",
          "[f33][io][kml]") {
    const fs::path dir = make_temp_dir("kml");

    VectorDataset ds;
    ds.name = "Sites & <Regions>";
    VectorFeature pg;
    pg.id = "Zone <A & B>";
    pg.kind = VectorGeomKind::Polygon;
    pg.has_z = true;
    pg.vertices = {{-105.0, 40.0, 1600.0}, {-104.0, 40.0, 1600.0},
                   {-104.0, 41.0, 1600.0}, {-105.0, 41.0, 1600.0}};
    pg.holes = {{{-104.8, 40.2, 1600.0}, {-104.2, 40.2, 1600.0},
                 {-104.2, 40.8, 1600.0}, {-104.8, 40.8, 1600.0}}};
    pg.set_attr("LABEL", std::string("North & South"));
    pg.set_attr("ELEV", 1600.5);
    ds.features.push_back(pg);

    const fs::path kml = dir / "holes.kml";
    REQUIRE(write_vector_file(kml, ds).has_value());
    const std::string kml_txt = read_text(kml);
    REQUIRE(kml_txt.find("&amp;") != std::string::npos);
    REQUIRE(kml_txt.find("<innerBoundaryIs>") != std::string::npos);
    REQUIRE(kml_txt.find("<ExtendedData>") != std::string::npos);

    auto back = read_vector_file(kml);
    REQUIRE(back.has_value());
    REQUIRE(back->features.size() == 1);
    REQUIRE(back->features[0].id == "Zone <A & B>");
    REQUIRE(back->features[0].holes.size() == 1);
    REQUIRE(back->features[0].holes[0].size() == 4);
    REQUIRE(back->features[0].attr_string("LABEL").value() == "North & South");
    REQUIRE(back->features[0].attr_double("ELEV").value() == Approx(1600.5));

    // MultiGeometry KML parsing
    const fs::path multi_kml = dir / "multi.kml";
    write_text(multi_kml,
               "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
               "<kml xmlns=\"http://www.opengis.net/kml/2.2\"><Document>"
               "<Placemark><name>Cluster1</name>"
               "<ExtendedData><SimpleData name=\"GROUP\">Alpha</SimpleData></ExtendedData>"
               "<MultiGeometry>"
               "<Point><coordinates>10,20,30</coordinates></Point>"
               "<LineString><coordinates>0,0,0 5,5,5</coordinates></LineString>"
               "</MultiGeometry></Placemark></Document></kml>\n");
    auto multi = read_vector_file(multi_kml);
    REQUIRE(multi.has_value());
    REQUIRE(multi->features.size() == 2);
    REQUIRE(multi->features[0].attr_string("GROUP").value() == "Alpha");
    REQUIRE(multi->features[1].attr_string("GROUP").value() == "Alpha");

    fs::remove_all(dir);
}

TEST_CASE("F-33: DXF CIRCLE/ARC/ELLIPSE/TEXT/MTEXT/3DFACE, bulge 42, holes, XDATA & contour .gsr2",
          "[f33][io][dxf]") {
    const fs::path dir = make_temp_dir("dxf");

    // 1. Hand-crafted DXF with CIRCLE, ARC, ELLIPSE, TEXT, MTEXT, 3DFACE, bulge 42
    const fs::path cad = dir / "entities.dxf";
    write_text(cad,
        "0\nSECTION\n2\nENTITIES\n"
        "0\nCIRCLE\n8\nWELLS\n10\n100.0\n20\n200.0\n30\n50.0\n40\n10.0\n"
        "0\nARC\n8\nARCS\n10\n0.0\n20\n0.0\n40\n5.0\n50\n0.0\n51\n90.0\n"
        "0\nELLIPSE\n8\nELL\n10\n10.0\n20\n10.0\n11\n4.0\n21\n0.0\n40\n0.5\n41\n0.0\n42\n6.28318530718\n"
        "0\nTEXT\n8\nLABELS\n10\n5.0\n20\n6.0\n40\n2.5\n50\n45.0\n1\nBenchMark1\n"
        "0\nMTEXT\n8\nLABELS\n10\n7.0\n20\n8.0\n40\n1.5\n3\nPartA \n1\nPartB\n"
        "0\n3DFACE\n8\nMESH\n"
        "10\n0.0\n20\n0.0\n30\n1.0\n"
        "11\n1.0\n21\n0.0\n31\n2.0\n"
        "12\n1.0\n22\n1.0\n32\n3.0\n"
        "13\n0.0\n23\n1.0\n33\n4.0\n"
        "0\nLWPOLYLINE\n8\nBULGE\n90\n2\n70\n0\n10\n0.0\n20\n0.0\n42\n1.0\n10\n10.0\n20\n0.0\n"
        "0\nENDSEC\n0\nEOF\n");

    auto ds = read_vector_file(cad);
    REQUIRE(ds.has_value());
    REQUIRE(ds->features.size() == 7);
    // CIRCLE
    REQUIRE(ds->features[0].kind == VectorGeomKind::Polygon);
    REQUIRE(ds->features[0].vertices.size() == 64);
    REQUIRE(ds->features[0].attr_string("DXF_ENTITY").value() == "CIRCLE");
    REQUIRE(ds->features[0].attr_double("RADIUS").value() == Approx(10.0));
    // ARC
    REQUIRE(ds->features[1].kind == VectorGeomKind::Polyline);
    REQUIRE(ds->features[1].vertices.size() >= 5);
    REQUIRE(ds->features[1].vertices.front().x == Approx(5.0).margin(1e-6));
    REQUIRE(ds->features[1].vertices.back().y == Approx(5.0).margin(1e-6));
    // ELLIPSE
    REQUIRE(ds->features[2].kind == VectorGeomKind::Polygon);
    REQUIRE(ds->features[2].attr_string("DXF_ENTITY").value() == "ELLIPSE");
    // TEXT
    REQUIRE(ds->features[3].kind == VectorGeomKind::Point);
    REQUIRE(ds->features[3].attr_string("TEXT").value() == "BenchMark1");
    REQUIRE(ds->features[3].attr_double("TEXT_HEIGHT").value() == Approx(2.5));
    // MTEXT
    REQUIRE(ds->features[4].attr_string("TEXT").value() == "PartA PartB");
    // 3DFACE
    REQUIRE(ds->features[5].kind == VectorGeomKind::Polygon);
    REQUIRE(ds->features[5].has_z);
    REQUIRE(ds->features[5].vertices.size() == 4);
    REQUIRE(ds->features[5].vertices[3].z == Approx(4.0));
    // LWPOLYLINE with bulge=1.0 (semicircle from (0,0) to (10,0) through (5,-5))
    REQUIRE(ds->features[6].vertices.size() > 4);
    const auto& mid = ds->features[6].vertices[ds->features[6].vertices.size() / 2];
    REQUIRE(mid.x == Approx(5.0).margin(1e-3));
    REQUIRE(mid.y == Approx(-5.0).margin(1e-3));

    // 2. DXF polygon holes + XDATA attributes round-trip
    VectorDataset hds;
    VectorFeature hp;
    hp.layer = "ZONES";
    hp.kind = VectorGeomKind::Polygon;
    hp.vertices = {{0.0, 0.0, 0.0}, {10.0, 0.0, 0.0}, {10.0, 10.0, 0.0}, {0.0, 10.0, 0.0}};
    hp.holes = {{{2.0, 2.0, 0.0}, {4.0, 2.0, 0.0}, {4.0, 4.0, 0.0}, {2.0, 4.0, 0.0}}};
    hp.set_attr("ROCK", std::string("Granite"));
    hp.set_attr("DENSITY", 2.65);
    hds.features.push_back(hp);
    const fs::path hdxf = dir / "holes_xdata.dxf";
    REQUIRE(write_vector_file(hdxf, hds).has_value());
    auto hback = read_vector_file(hdxf);
    REQUIRE(hback.has_value());
    REQUIRE(hback->features.size() == 1);
    REQUIRE(hback->features[0].holes.size() == 1);
    REQUIRE(hback->features[0].attr_string("ROCK").value() == "Granite");
    REQUIRE(hback->features[0].attr_double("DENSITY").value() == Approx(2.65));

    // 3. Export Contours writes .gsr2 sidecar for both DXF and 3D SHP
    const auto crs_utm13 = gs::crs::sidecar_from_epsg(32613).value();
    std::vector<ContourLine> contours = {
        {100.0, true, false, {{500000.0, 4400000.0}, {500100.0, 4400100.0}}},
    };
    const fs::path cdxf = dir / "cnt.dxf";
    REQUIRE(export_contours_dxf_64bit(cdxf, contours, false, crs_utm13).has_value());
    REQUIRE(fs::exists(dir / "cnt.prj"));
    REQUIRE(fs::exists(dir / "cnt.gsr2"));

#if defined(GS_IO_HAS_GDAL) && GS_IO_HAS_GDAL
    const fs::path cshp = dir / "cnt_shp.shp";
    REQUIRE(export_contours_shp_3d(cshp, contours, crs_utm13).has_value());
    REQUIRE(fs::exists(dir / "cnt_shp.prj"));
    REQUIRE(fs::exists(dir / "cnt_shp.gsr2"));
#endif

    fs::remove_all(dir);
}

TEST_CASE("F-33: Binary little-endian PLY with extra vertex properties & GPX multi-layer",
          "[f33][io][ply][gpx]") {
    const fs::path dir = make_temp_dir("ply_gpx");

    // Binary little-endian PLY with extra vertex properties
    VectorDataset pds;
    for (int i = 0; i < 3; ++i) {
        VectorFeature f;
        f.kind = VectorGeomKind::Point;
        f.has_z = true;
        f.vertices = {{double(i) * 1.5, double(i) * 2.5, double(i) * 3.5}};
        f.set_attr("intensity", 100.0 + double(i) * 25.0);
        f.set_attr("red", double(i * 50));
        pds.features.push_back(f);
    }
    const fs::path ply = dir / "cloud_bin.ply";
    VectorWriteOptions wopts;
    wopts.ply_binary = true;
    REQUIRE(write_vector_file(ply, pds, wopts).has_value());
    const std::string hdr_check = read_text(ply);
    REQUIRE(hdr_check.find("format binary_little_endian 1.0") != std::string::npos);

    auto pback = read_vector_file(ply);
    REQUIRE(pback.has_value());
    REQUIRE(pback->features.size() == 3);
    REQUIRE(pback->features[2].vertices[0].z == Approx(7.0));
    REQUIRE(pback->features[2].attr_double("intensity").value() == Approx(150.0));
    REQUIRE(pback->features[1].attr_double("red").value() == Approx(50.0));

#if defined(GS_IO_HAS_GDAL) && GS_IO_HAS_GDAL
    // GPX multi-layer (waypoints + routes + tracks)
    VectorDataset gpx_ds;
    gpx_ds.crs = gs::crs::sidecar_from_epsg(4326).value();
    VectorFeature wpt;
    wpt.id = "Camp";
    wpt.kind = VectorGeomKind::Point;
    wpt.has_z = true;
    wpt.vertices = {{-105.2, 40.0, 1650.0}};
    gpx_ds.features.push_back(wpt);

    VectorFeature rte;
    rte.id = "Route1";
    rte.layer = "routes";
    rte.kind = VectorGeomKind::Polyline;
    rte.vertices = {{-105.2, 40.0, 0.0}, {-105.1, 40.1, 0.0}};
    gpx_ds.features.push_back(rte);

    VectorFeature trk;
    trk.id = "Track1";
    trk.layer = "tracks";
    trk.kind = VectorGeomKind::Polyline;
    trk.vertices = {{-105.3, 40.0, 0.0}, {-105.25, 40.05, 0.0}};
    gpx_ds.features.push_back(trk);

    const fs::path gpx = dir / "trip.gpx";
    REQUIRE(write_vector_file(gpx, gpx_ds).has_value());
    auto gpx_back = read_vector_file(gpx);
    REQUIRE(gpx_back.has_value());
    REQUIRE(gpx_back->features.size() >= 3);
#endif

    fs::remove_all(dir);
}

// =============================================================================
//  4. Geosoft Binary .grd, CPS-3, SRTM .hgt, VTK, STL & RAW Grid Codecs
// =============================================================================

TEST_CASE("F-33: Geosoft Binary .grd, CPS-3 ASCII & SRTM .hgt (1201x1201) round-trips",
          "[f33][io][grids]") {
    const fs::path dir = make_temp_dir("grids");
    JobContext job;

    // 4A. Geosoft Binary .grd (512-byte header)
    {
        Grid2D g;
        g.geom = {4, 5, 500000.0, 500040.0, 4400000.0, 4400030.0};
        g.z.resize(20);
        for (uint64_t r = 0; r < 4; ++r) {
            for (uint64_t c = 0; c < 5; ++c) {
                g.at(r, c) = 100.0 + double(r) * 10.0 + double(c) * 1.5;
            }
        }
        g.at(2, 3) = kNoDataValue;
        g.recompute_extents();

        const fs::path grd = dir / "geosoft.grd";
        REQUIRE(save_grid(g, grd, GridFormat::GeosoftBinary, job).has_value());
        REQUIRE(fs::file_size(grd) == 512u + 20u * 4u);

        auto det = detect_grid_format(grd);
        REQUIRE(det.has_value());
        REQUIRE(*det == GridFormat::GeosoftBinary);

        auto back = load_grid(grd, job);
        REQUIRE(back.has_value());
        REQUIRE(back->geom.rows == 4);
        REQUIRE(back->geom.cols == 5);
        REQUIRE(back->geom.xmin == Approx(500000.0));
        REQUIRE(back->geom.ymax == Approx(4400030.0));
        REQUIRE(is_nodata(back->at(2, 3)));
        REQUIRE(back->at(3, 4) == Approx(136.0).margin(1e-4));
    }

    // 4B. CPS-3 ASCII Grid (FSASCI / FSLIMI / FSNROW)
    {
        Grid2D g;
        g.geom = {3, 4, 10.0, 40.0, 20.0, 40.0};
        g.z = {1.5, 2.5, 3.5, 4.5,
               5.5, kNoDataValue, 7.5, 8.5,
               9.5, 10.5, 11.5, 12.5};
        g.recompute_extents();

        const fs::path cps = dir / "surface.cps";
        REQUIRE(save_grid(g, cps, GridFormat::Cps3, job).has_value());
        const std::string txt = read_text(cps);
        REQUIRE(txt.find("FSASCI") != std::string::npos);
        REQUIRE(txt.find("FSLIMI") != std::string::npos);
        REQUIRE(txt.find("FSNROW 3 4") != std::string::npos);

        auto back = load_grid(cps, job);
        REQUIRE(back.has_value());
        REQUIRE(back->geom.rows == 3);
        REQUIRE(back->geom.cols == 4);
        REQUIRE(is_nodata(back->at(1, 1)));
        REQUIRE(back->at(0, 0) == Approx(1.5));
        REQUIRE(back->at(2, 3) == Approx(12.5));
    }

    // 4C. SRTM .hgt (1201x1201 16-bit big-endian, filename lat/lon parsing)
    {
        constexpr uint64_t kN = 1201;
        Grid2D g;
        g.geom = {kN, kN, -122.0, -121.0, 37.0, 38.0};
        g.z.assign(kN * kN, 250.0);
        g.at(0, 0) = 12.0;
        g.at(kN - 1, kN - 1) = 1485.0;
        g.at(600, 600) = kNoDataValue;
        g.recompute_extents();

        const fs::path hgt = dir / "N37W122.hgt";
        REQUIRE(save_grid(g, hgt, GridFormat::SrtmHgt, job).has_value());
        REQUIRE(fs::file_size(hgt) == kN * kN * 2u);

        auto back = load_grid(hgt, job);
        REQUIRE(back.has_value());
        REQUIRE(back->geom.rows == kN);
        REQUIRE(back->geom.cols == kN);
        REQUIRE(back->geom.xmin == Approx(-122.0));
        REQUIRE(back->geom.xmax == Approx(-121.0));
        REQUIRE(back->geom.ymin == Approx(37.0));
        REQUIRE(back->geom.ymax == Approx(38.0));
        REQUIRE(back->at(0, 0) == Approx(12.0));
        REQUIRE(back->at(kN - 1, kN - 1) == Approx(1485.0));
        REQUIRE(is_nodata(back->at(600, 600)));
    }

    fs::remove_all(dir);
}

TEST_CASE("F-33: Native VTK (RECTILINEAR/STRUCTURED_POINTS/STRUCTURED_GRID), STL & RAW readers",
          "[f33][io][vtk][stl][raw]") {
    const fs::path dir = make_temp_dir("native_readers");
    JobContext job;

    Grid2D src;
    src.geom = {4, 5, 100.0, 108.0, 200.0, 206.0};
    src.z.resize(20);
    for (uint64_t r = 0; r < 4; ++r) {
        for (uint64_t c = 0; c < 5; ++c) {
            src.at(r, c) = 10.0 + double(r) * 4.0 + double(c) * 1.5;
        }
    }
    src.recompute_extents();

    // 1. VTK RECTILINEAR_GRID round-trip
    const fs::path vtk_rect = dir / "rect.vtk";
    REQUIRE(save_grid(src, vtk_rect, GridFormat::Vtk, job).has_value());
    auto from_rect = load_grid(vtk_rect, job);
    REQUIRE(from_rect.has_value());
    REQUIRE(from_rect->geom.rows == 4);
    REQUIRE(from_rect->geom.cols == 5);
    REQUIRE(from_rect->at(3, 4) == Approx(src.at(3, 4)));

    // 2. VTK STRUCTURED_POINTS reader
    const fs::path vtk_sp = dir / "sp.vtk";
    write_text(vtk_sp,
        "# vtk DataFile Version 3.0\nTest SP\nASCII\n"
        "DATASET STRUCTURED_POINTS\n"
        "DIMENSIONS 3 2 1\n"
        "ORIGIN 10.0 20.0 0.0\n"
        "SPACING 5.0 10.0 1.0\n"
        "POINT_DATA 6\nSCALARS elev double 1\nLOOKUP_TABLE default\n"
        "1.0 2.0 3.0 4.0 5.0 6.0\n");
    auto from_sp = load_grid(vtk_sp, job);
    REQUIRE(from_sp.has_value());
    REQUIRE(from_sp->geom.rows == 2);
    REQUIRE(from_sp->geom.cols == 3);
    REQUIRE(from_sp->geom.xmin == Approx(10.0));
    REQUIRE(from_sp->geom.xmax == Approx(20.0));
    REQUIRE(from_sp->geom.ymax == Approx(30.0));
    REQUIRE(from_sp->at(1, 2) == Approx(6.0));

    // 3. VTK STRUCTURED_GRID reader (elevations from point Z)
    const fs::path vtk_sg = dir / "sg.vtk";
    write_text(vtk_sg,
        "# vtk DataFile Version 3.0\nTest SG\nASCII\n"
        "DATASET STRUCTURED_GRID\n"
        "DIMENSIONS 2 2 1\n"
        "POINTS 4 double\n"
        "0 0 11.5\n10 0 12.5\n0 10 13.5\n10 10 14.5\n");
    auto from_sg = load_grid(vtk_sg, job);
    REQUIRE(from_sg.has_value());
    REQUIRE(from_sg->geom.rows == 2);
    REQUIRE(from_sg->geom.cols == 2);
    REQUIRE(from_sg->at(1, 1) == Approx(14.5));

    // 4. Binary STL grid round-trip
    const fs::path stl_path = dir / "terrain.stl";
    REQUIRE(save_grid(src, stl_path, GridFormat::Stl, job).has_value());
    auto from_stl = load_grid(stl_path, job);
    REQUIRE(from_stl.has_value());
    REQUIRE(from_stl->geom.rows == 4);
    REQUIRE(from_stl->geom.cols == 5);
    REQUIRE(from_stl->at(0, 0) == Approx(10.0).margin(1e-3));
    REQUIRE(from_stl->at(3, 4) == Approx(src.at(3, 4)).margin(1e-3));

    // 5. RAW grid read via companion header & explicit load_raw_grid()
    const fs::path raw_path = dir / "elev.raw";
    REQUIRE(save_grid(src, raw_path, GridFormat::Raw, job).has_value());
    auto from_raw_hdr = load_grid(raw_path, job);
    REQUIRE(from_raw_hdr.has_value());
    REQUIRE(from_raw_hdr->geom.rows == 4);
    REQUIRE(from_raw_hdr->geom.cols == 5);
    REQUIRE(from_raw_hdr->at(2, 3) == Approx(src.at(2, 3)));

    auto from_raw_explicit = load_raw_grid(raw_path, src.geom, job);
    REQUIRE(from_raw_explicit.has_value());
    REQUIRE(from_raw_explicit->at(3, 4) == Approx(src.at(3, 4)));

    fs::remove_all(dir);
}

// =============================================================================
//  5. TGA / PNM / SUN / SGI-RGB Raster Exports & Gray8/Gray16/Gray32F Depths
// =============================================================================

TEST_CASE("F-33: TGA, PNM, Sun Raster, SGI RGB & 8/16/32F grayscale raster export",
          "[f33][io][raster]") {
    const fs::path dir = make_temp_dir("raster_f33");
    constexpr uint32_t kW = 16, kH = 12;
    std::vector<uint8_t> rgba(kW * kH * 4u);
    for (uint32_t y = 0; y < kH; ++y) {
        for (uint32_t x = 0; x < kW; ++x) {
            const std::size_t i = (y * kW + x) * 4u;
            rgba[i + 0] = static_cast<uint8_t>(x * 16);
            rgba[i + 1] = static_cast<uint8_t>(y * 20);
            rgba[i + 2] = 100;
            rgba[i + 3] = 255;
        }
    }

    // 1. TGA (24-bit true-color)
    {
        const fs::path tga = dir / "out.tga";
        RasterExportOptions opts;
        opts.color_depth = ColorDepth::Bit24;
        auto rep = export_raster_rgba(tga, rgba, kW, kH, opts);
        REQUIRE(rep.has_value());
        REQUIRE(rep->format == RasterExportFormat::Tga);
        const auto bytes = read_binary(tga);
        REQUIRE(bytes.size() == 18u + kW * kH * 3u);
        REQUIRE(bytes[2] == 2);   // uncompressed RGB
        REQUIRE(bytes[16] == 24);
    }

    // 2. PNM: PPM (P6 RGB) and PGM (P5 16-bit Gray16)
    {
        const fs::path ppm = dir / "out.ppm";
        RasterExportOptions opts;
        opts.color_depth = ColorDepth::Bit24;
        REQUIRE(export_raster_rgba(ppm, rgba, kW, kH, opts).has_value());
        const auto bytes = read_binary(ppm);
        REQUIRE(bytes[0] == 'P');
        REQUIRE(bytes[1] == '6');

        const fs::path pgm16 = dir / "gray16.pgm";
        opts.color_depth = ColorDepth::Gray16;
        auto rep16 = export_raster_rgba(pgm16, rgba, kW, kH, opts);
        REQUIRE(rep16.has_value());
        REQUIRE(rep16->effective_depth == ColorDepth::Gray16);
        const auto gbytes = read_binary(pgm16);
        const std::string hdr(reinterpret_cast<const char*>(gbytes.data()), 16);
        REQUIRE(hdr.find("P5\n16 12\n65535\n") == 0);
        REQUIRE(gbytes.size() == std::string("P5\n16 12\n65535\n").size() + kW * kH * 2u);
    }

    // 3. Sun Raster (.ras)
    {
        const fs::path ras = dir / "out.ras";
        RasterExportOptions opts;
        opts.color_depth = ColorDepth::Gray8;
        auto rep = export_raster_rgba(ras, rgba, kW, kH, opts);
        REQUIRE(rep.has_value());
        REQUIRE(rep->format == RasterExportFormat::Sun);
        const auto bytes = read_binary(ras);
        REQUIRE(bytes.size() == 32u + kW * kH);
        const uint32_t magic = (uint32_t(bytes[0]) << 24) | (uint32_t(bytes[1]) << 16) |
                               (uint32_t(bytes[2]) << 8) | uint32_t(bytes[3]);
        REQUIRE(magic == 0x59a66a95u);
    }

    // 4. SGI RGB (.rgb) — 16-bit grayscale & 24-bit RGB
    {
        const fs::path rgb = dir / "out.rgb";
        RasterExportOptions opts;
        opts.color_depth = ColorDepth::Gray16;
        auto rep = export_raster_rgba(rgb, rgba, kW, kH, opts);
        REQUIRE(rep.has_value());
        REQUIRE(rep->format == RasterExportFormat::Rgb);
        const auto bytes = read_binary(rgb);
        REQUIRE(bytes.size() == 512u + kW * kH * 2u);
        REQUIRE(bytes[0] == 0x01);
        REQUIRE(bytes[1] == 0xDA);
        REQUIRE(bytes[3] == 2);  // 2 bytes per channel
    }

#if defined(GS_IO_HAS_GDAL) && GS_IO_HAS_GDAL
    // 5. GeoTIFF Gray16 & Gray32F via GDAL
    {
        ensure_gdal_registered();
        const fs::path t16 = dir / "gray16.tif";
        RasterExportOptions o16;
        o16.color_depth = ColorDepth::Gray16;
        REQUIRE(export_raster_rgba(t16, rgba, kW, kH, o16).has_value());
        GDALDatasetH ds16 = GDALOpen(t16.string().c_str(), GA_ReadOnly);
        REQUIRE(ds16 != nullptr);
        REQUIRE(GDALGetRasterCount(ds16) == 1);
        REQUIRE(GDALGetRasterDataType(GDALGetRasterBand(ds16, 1)) == GDT_UInt16);
        GDALClose(ds16);

        const fs::path t32 = dir / "gray32f.tif";
        RasterExportOptions o32;
        o32.color_depth = ColorDepth::Gray32F;
        REQUIRE(export_raster_rgba(t32, rgba, kW, kH, o32).has_value());
        GDALDatasetH ds32 = GDALOpen(t32.string().c_str(), GA_ReadOnly);
        REQUIRE(ds32 != nullptr);
        REQUIRE(GDALGetRasterCount(ds32) == 1);
        REQUIRE(GDALGetRasterDataType(GDALGetRasterBand(ds32, 1)) == GDT_Float32);
        GDALClose(ds32);
    }
#endif

    fs::remove_all(dir);
}

// =============================================================================
//  6. AutoCAD / Surfer .PAT Fill-Pattern Codec
// =============================================================================

TEST_CASE("F-33: .PAT fill-pattern parser and serializer round-trip", "[f33][io][pat]") {
    const std::string pat_src =
        "; Geological & ANSI hatch patterns\n"
        "*ANSI31, ANSI Iron, Brick, Stone masonry\n"
        "45, 0, 0, 0, 0.125\n"
        "*SANDSTONE, Dashed geological bedding\n"
        "0, 0, 0, 0, 0.25, 0.15, -0.1, 0, -0.1 ; inline comment\n"
        "90, 0.125, 0, 0.25, 0.5, 0.05, -0.2\n";

    auto parsed = parse_pat(pat_src);
    REQUIRE(parsed.has_value());
    REQUIRE(parsed->size() == 2);
    REQUIRE(parsed->at(0).name == "ANSI31");
    REQUIRE(parsed->at(0).description == "ANSI Iron, Brick, Stone masonry");
    REQUIRE(parsed->at(0).lines.size() == 1);
    REQUIRE(parsed->at(0).lines[0].angle_deg == Approx(45.0));
    REQUIRE(parsed->at(0).lines[0].delta_y == Approx(0.125));
    REQUIRE(parsed->at(0).lines[0].dashes.empty());

    REQUIRE(parsed->at(1).name == "SANDSTONE");
    REQUIRE(parsed->at(1).lines.size() == 2);
    REQUIRE(parsed->at(1).lines[0].dashes.size() == 4);
    REQUIRE(parsed->at(1).lines[0].dashes[0] == Approx(0.15));
    REQUIRE(parsed->at(1).lines[0].dashes[1] == Approx(-0.1));
    REQUIRE(parsed->at(1).lines[0].dashes[2] == Approx(0.0));
    REQUIRE(parsed->at(1).lines[1].angle_deg == Approx(90.0));
    REQUIRE(parsed->at(1).lines[1].x_origin == Approx(0.125));

    const std::string round_str = serialize_pat(*parsed);
    auto back = parse_pat(round_str);
    REQUIRE(back.has_value());
    REQUIRE(back->size() == 2);
    REQUIRE(back->at(1).lines[0].dashes.size() == 4);
    REQUIRE(back->at(1).lines[1].dashes[1] == Approx(-0.2));

    // Malformed inputs fail cleanly
    REQUIRE_FALSE(parse_pat("; only comments\n").has_value());
    REQUIRE_FALSE(parse_pat("45, 0, 0, 0, 1\n").has_value());
    REQUIRE_FALSE(parse_pat("*BAD, too few cols\n45, 0, 0\n").has_value());
}
