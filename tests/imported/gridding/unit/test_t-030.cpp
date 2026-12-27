// =============================================================================
//  tests/unit/test_t-030.cpp — Non-destructive Excel codec & DB snapshot
//  importer tests (Task T-030, WS-03, Spec Ch. 3)
// =============================================================================

#include "../../libs/gs_io/src/excel_codec.hpp"
#include "../../libs/gs_io/src/db_import.hpp"

#include <zip.h>
#include <sqlite3.h>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>
#include <cstddef>
#include <iterator>

using Catch::Approx;
using namespace gs::io;

namespace {

std::filesystem::path make_temp_dir() {
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    const std::filesystem::path p =
        std::filesystem::temp_directory_path() / ("gs_t030_" + std::to_string(stamp));
    std::filesystem::create_directories(p);
    return p;
}

std::string read_bytes(const std::filesystem::path& p) {
    std::ifstream f(p, std::ios::binary);
    return std::string((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
}

void write_bytes(const std::filesystem::path& p, const std::string& data) {
    std::ofstream f(p, std::ios::binary);
    f.write(data.data(), static_cast<std::streamsize>(data.size()));
}

const ExcelArchiveEntry* find_entry(const std::vector<ExcelArchiveEntry>& entries,
                                    const std::string& name) {
    for (const auto& e : entries) {
        if (e.name == name) return &e;
    }
    return nullptr;
}

/// Compose a small OpenXML package that uses sharedStrings + formula string
/// results + a custom date format, exercising the reader's less common paths.
bool write_shared_string_workbook(const std::filesystem::path& path) {
    const std::string ct =
        "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>"
        "<Types xmlns=\"http://schemas.openxmlformats.org/package/2006/content-types\">"
        "<Default Extension=\"rels\" ContentType=\"application/vnd.openxmlformats-package.relationships+xml\"/>"
        "<Default Extension=\"xml\" ContentType=\"application/xml\"/>"
        "<Override PartName=\"/xl/workbook.xml\" ContentType=\"application/vnd.openxmlformats-officedocument.spreadsheetml.sheet.main+xml\"/>"
        "<Override PartName=\"/xl/worksheets/sheet1.xml\" ContentType=\"application/vnd.openxmlformats-officedocument.spreadsheetml.worksheet+xml\"/>"
        "<Override PartName=\"/xl/worksheets/sheet2.xml\" ContentType=\"application/vnd.openxmlformats-officedocument.spreadsheetml.worksheet+xml\"/>"
        "<Override PartName=\"/xl/styles.xml\" ContentType=\"application/vnd.openxmlformats-officedocument.spreadsheetml.styles+xml\"/>"
        "<Override PartName=\"/xl/sharedStrings.xml\" ContentType=\"application/vnd.openxmlformats-officedocument.spreadsheetml.sharedStrings+xml\"/>"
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
        "<sheets>"
        "<sheet name=\"Data\" sheetId=\"1\" r:id=\"rId1\"/>"
        "<sheet name=\"Notes\" sheetId=\"2\" r:id=\"rId2\"/>"
        "</sheets></workbook>";
    const std::string wb_rels =
        "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>"
        "<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\">"
        "<Relationship Id=\"rId1\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/worksheet\" Target=\"worksheets/sheet1.xml\"/>"
        "<Relationship Id=\"rId2\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/worksheet\" Target=\"worksheets/sheet2.xml\"/>"
        "<Relationship Id=\"rId3\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/styles\" Target=\"styles.xml\"/>"
        "<Relationship Id=\"rId4\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/sharedStrings\" Target=\"sharedStrings.xml\"/>"
        "</Relationships>";
    const std::string sst =
        "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>"
        "<sst xmlns=\"http://schemas.openxmlformats.org/spreadsheetml/2006/main\" count=\"4\" uniqueCount=\"4\">"
        "<si><t>Site</t></si>"
        "<si><t>Alpha &amp; Beta</t></si>"
        "<si><r><t>Rich</t></r><r><t>Text</t></r></si>"
        "<si><t>Delta</t></si>"
        "</sst>";
    // xf 0 = General; xf 1 = custom date "yyyy-mm-dd" (numFmtId 164).
    const std::string styles =
        "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>"
        "<styleSheet xmlns=\"http://schemas.openxmlformats.org/spreadsheetml/2006/main\">"
        "<numFmts count=\"1\"><numFmt numFmtId=\"164\" formatCode=\"yyyy-mm-dd\"/></numFmts>"
        "<cellXfs count=\"2\">"
        "<xf numFmtId=\"0\" fontId=\"0\" fillId=\"0\" borderId=\"0\" xfId=\"0\"/>"
        "<xf numFmtId=\"164\" fontId=\"0\" fillId=\"0\" borderId=\"0\" xfId=\"0\" applyNumberFormat=\"1\"/>"
        "</cellXfs>"
        "</styleSheet>";
    const std::string sheet1 =
        "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>"
        "<worksheet xmlns=\"http://schemas.openxmlformats.org/spreadsheetml/2006/main\">"
        "<sheetData>"
        "<row r=\"1\"><c r=\"A1\" t=\"s\"><v>0</v></c><c r=\"B1\" t=\"s\"><v>1</v></c>"
        "<c r=\"C1\" t=\"s\"><v>2</v></c></row>"
        "<row r=\"2\"><c r=\"A2\"><v>10.5</v></c>"
        "<c r=\"B2\" s=\"1\"><v>45658</v></c>"  // 2025-01-01 serial
        "<c r=\"C2\" t=\"b\"><v>1</v></c></row>"
        "<row r=\"3\"><c r=\"A3\" t=\"str\"><f>B2+1</f><v>computed</v></c>"
        "<c r=\"B3\" t=\"inlineStr\"><is><t>inline</t></is></c></row>"
        "</sheetData></worksheet>";
    const std::string sheet2 =
        "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>"
        "<worksheet xmlns=\"http://schemas.openxmlformats.org/spreadsheetml/2006/main\">"
        "<sheetData><row r=\"1\"><c r=\"A1\" t=\"s\"><v>3</v></c></row></sheetData>"
        "</worksheet>";

    int err = 0;
    zip_t* za = zip_open(path.string().c_str(), ZIP_CREATE | ZIP_TRUNCATE, &err);
    if (!za) return false;
    auto put = [&](const char* name, const std::string& data) {
        zip_source_t* src = zip_source_buffer(za, data.data(), data.size(), 0);
        zip_file_add(za, name, src, ZIP_FL_ENC_UTF_8 | ZIP_FL_OVERWRITE);
    };
    put("[Content_Types].xml", ct);
    put("_rels/.rels", rels);
    put("xl/workbook.xml", wb);
    put("xl/_rels/workbook.xml.rels", wb_rels);
    put("xl/sharedStrings.xml", sst);
    put("xl/styles.xml", styles);
    put("xl/worksheets/sheet1.xml", sheet1);
    put("xl/worksheets/sheet2.xml", sheet2);
    return zip_close(za) == 0;
}

}  // namespace

// ============================================================================
//  Excel: A1 references
// ============================================================================

TEST_CASE("T-030 A1 cell reference helpers", "[t030][excel]") {
    REQUIRE(excel_cell_ref_name(0, 0) == "A1");
    REQUIRE(excel_cell_ref_name(0, 25) == "Z1");
    REQUIRE(excel_cell_ref_name(0, 26) == "AA1");
    REQUIRE(excel_cell_ref_name(9, 27) == "AB10");

    auto a = excel_parse_cell_ref("AB10");
    REQUIRE(a.has_value());
    REQUIRE(a->first == 9);
    REQUIRE(a->second == 27);

    auto abs = excel_parse_cell_ref("$B$2");
    REQUIRE(abs.has_value());
    REQUIRE(abs->first == 1);
    REQUIRE(abs->second == 1);

    REQUIRE_FALSE(excel_parse_cell_ref("").has_value());
    REQUIRE_FALSE(excel_parse_cell_ref("123").has_value());
    REQUIRE_FALSE(excel_parse_cell_ref("A").has_value());
    REQUIRE_FALSE(excel_parse_cell_ref("A0").has_value());
}

// ============================================================================
//  Excel: write + read round trip
// ============================================================================

TEST_CASE("T-030 Excel write/read round-trip preserves cell types", "[t030][excel]") {
    const auto dir = make_temp_dir();
    const auto path = dir / "roundtrip.xlsx";

    TabularTable table;
    table.headers = {"Name", "X", "Y"};
    table.rows = {
        {TabularCell::from_text("Alpha"), TabularCell::from_number(1.5), TabularCell::from_number(-2.25)},
        {TabularCell::from_text("Beta & <Gamma>"), TabularCell::from_number(1e-9), TabularCell::blank()},
        {TabularCell::from_text("Delta"), TabularCell::from_datetime(45658.5), TabularCell::from_number(42.0)},
    };

    ExcelWriteOptions wopts;
    wopts.sheet_name = "Survey";
    auto wr = excel_write_new(path, table, wopts);
    REQUIRE(wr.has_value());

    auto sheets = excel_list_sheets(path);
    REQUIRE(sheets.has_value());
    REQUIRE(sheets->size() == 1);
    REQUIRE(sheets->front().name == "Survey");

    auto read = excel_read_sheet(path, ExcelImportOptions{"Survey", 0, false, true, 0});
    REQUIRE(read.has_value());
    REQUIRE(read->rows.size() == 3);
    REQUIRE(read->at(0, 0).is_text());
    REQUIRE(read->at(0, 0).text == "Alpha");
    REQUIRE(read->at(0, 1).number == Approx(1.5));
    REQUIRE(read->at(0, 2).number == Approx(-2.25));
    REQUIRE(read->at(1, 0).text == "Beta & <Gamma>");
    REQUIRE(read->at(1, 1).number == Approx(1e-9));
    REQUIRE(read->at(1, 2).is_blank());
    REQUIRE(read->at(2, 1).is_datetime());
    REQUIRE(read->at(2, 1).number == Approx(45658.5));
    REQUIRE(read->at(2, 2).number == Approx(42.0));

    // Headers written & promoted when requested.
    const auto path_hdr = dir / "roundtrip_hdr.xlsx";
    ExcelWriteOptions hwopts = wopts;
    hwopts.first_row_headers = true;
    REQUIRE(excel_write_new(path_hdr, table, hwopts).has_value());
    ExcelImportOptions hopts;
    hopts.sheet = "Survey";
    hopts.first_row_headers = true;
    auto with_hdr = excel_read_sheet(path_hdr, hopts);
    REQUIRE(with_hdr.has_value());
    REQUIRE(with_hdr->headers.size() == 3);
    REQUIRE(with_hdr->headers[0] == "Name");
    REQUIRE(with_hdr->headers[2] == "Y");
    REQUIRE(with_hdr->row_count() == 3);

    // Unknown sheet name / index give errors.
    ExcelImportOptions bad;
    bad.sheet = "Nope";
    REQUIRE_FALSE(excel_read_sheet(path, bad).has_value());
    ExcelImportOptions bad_idx;
    bad_idx.sheet_index = 5;
    REQUIRE_FALSE(excel_read_sheet(path, bad_idx).has_value());

    std::filesystem::remove_all(dir);
}

// ============================================================================
//  Excel: reader handles sharedStrings, formula strings, booleans, custom dates
// ============================================================================

TEST_CASE("T-030 Excel reader decodes shared strings, formulas, booleans & date formats",
          "[t030][excel]") {
    const auto dir = make_temp_dir();
    const auto path = dir / "custom.xlsx";
    REQUIRE(write_shared_string_workbook(path));

    ExcelImportOptions opts;
    opts.sheet = "Data";
    auto data = excel_read_sheet(path, opts);
    REQUIRE(data.has_value());
    REQUIRE(data->row_count() == 3);

    REQUIRE(data->at(0, 0).text == "Site");
    REQUIRE(data->at(0, 1).text == "Alpha & Beta");
    REQUIRE(data->at(0, 2).text == "RichText");

    REQUIRE(data->at(1, 0).number == Approx(10.5));
    // Custom yyyy-mm-dd format is detected as a date.
    REQUIRE(data->at(1, 1).is_datetime());
    REQUIRE(data->at(1, 1).number == Approx(45658.0));
    // Boolean -> Number 1.0.
    REQUIRE(data->at(1, 2).number == Approx(1.0));

    // Formula string result + inline string.
    REQUIRE(data->at(2, 0).is_text());
    REQUIRE(data->at(2, 0).text == "computed");
    REQUIRE(data->at(2, 1).text == "inline");

    // Second sheet works and keeps its own data.
    ExcelImportOptions opts2;
    opts2.sheet = "Notes";
    auto notes = excel_read_sheet(path, opts2);
    REQUIRE(notes.has_value());
    REQUIRE(notes->at(0, 0).text == "Delta");

    // detect_dates = false returns the raw serial as a Number.
    ExcelImportOptions nd;
    nd.sheet = "Data";
    nd.detect_dates = false;
    auto raw = excel_read_sheet(path, nd);
    REQUIRE(raw.has_value());
    REQUIRE(raw->at(1, 1).is_number());
    REQUIRE(raw->at(1, 1).number == Approx(45658.0));

    std::filesystem::remove_all(dir);
}

// ============================================================================
//  Excel: non-destructive edit — sheets 2..N + formats preserved
// ============================================================================

TEST_CASE("T-030 Editing sheet 1 preserves sheets 2..N and formats", "[t030][excel][nondestructive]") {
    const auto dir = make_temp_dir();
    const auto path = dir / "multi.xlsx";

    TabularTable t1;
    t1.rows = {
        {TabularCell::from_text("orig"), TabularCell::from_number(1.0)},
        {TabularCell::from_number(2.0), TabularCell::from_datetime(45658.0)},
    };
    TabularTable t2;
    t2.rows = {{TabularCell::from_text("second sheet payload"), TabularCell::from_number(99.5)}};
    TabularTable t3;
    t3.rows = {{TabularCell::from_text("third"), TabularCell::from_text("sheet")}};

    ExcelNamedTable nt1{"Main", t1};
    ExcelNamedTable nt2{"KeepMe", t2};
    ExcelNamedTable nt3{"AlsoKeep", t3};
    std::vector<ExcelNamedTable> named{nt1, nt2, nt3};
    auto wr = excel_write_workbook(path, named, ExcelFormat::Xlsx, false);
    REQUIRE(wr.has_value());

    // Record archive state before editing.
    auto before = excel_archive_entries(path);
    REQUIRE(before.has_value());
    const auto styles_before = excel_read_part(path, "xl/styles.xml");
    REQUIRE(styles_before.has_value());
    const auto sheet2_before = excel_read_part(path, "xl/worksheets/sheet2.xml");
    REQUIRE(sheet2_before.has_value());
    const auto sheet3_before = excel_read_part(path, "xl/worksheets/sheet3.xml");
    REQUIRE(sheet3_before.has_value());
    const auto wb_before = excel_read_part(path, "xl/workbook.xml");
    REQUIRE(wb_before.has_value());
    const auto sheet1_before = excel_read_part(path, "xl/worksheets/sheet1.xml");
    REQUIRE(sheet1_before.has_value());
    const std::size_t e_before = ExcelArchiveEntry{"xl/worksheets/sheet2.xml", 0, 0} == ExcelArchiveEntry{} ? 0 : 0;
    (void)e_before;

    // Edit sheet 1: overwrite A1, add C1, clear B2 (styled datetime cell),
    // and add a brand-new cell in A5.
    std::vector<ExcelCellEdit> edits = {
        {0, 0, TabularCell::from_text("edited")},
        {0, 2, TabularCell::from_number(7.25)},
        {1, 1, TabularCell::blank()},
        {4, 0, TabularCell::from_text("new row")},
    };
    REQUIRE(excel_set_cells(path, "Main", edits).has_value());

    // 1. Sheets 2..N, workbook, styles, all other archive entries are untouched.
    auto after = excel_archive_entries(path);
    REQUIRE(after.has_value());
    REQUIRE(after->size() == before->size());
    for (const auto& b : *before) {
        const auto* a = find_entry(*after, b.name);
        REQUIRE(a != nullptr);
        if (b.name == "xl/worksheets/sheet1.xml") {
            // Only the edited sheet changed.
            REQUIRE(a->crc32 != b.crc32);
        } else {
            REQUIRE(a->crc32 == b.crc32);
            REQUIRE(a->size == b.size);
        }
    }
    REQUIRE(excel_read_part(path, "xl/styles.xml")->compare(*styles_before) == 0);
    REQUIRE(excel_read_part(path, "xl/worksheets/sheet2.xml")->compare(*sheet2_before) == 0);
    REQUIRE(excel_read_part(path, "xl/worksheets/sheet3.xml")->compare(*sheet3_before) == 0);
    REQUIRE(excel_read_part(path, "xl/workbook.xml")->compare(*wb_before) == 0);

    // 2. Sheet 1 edits are readable.
    ExcelImportOptions mopts;
    mopts.sheet = "Main";
    auto main = excel_read_sheet(path, mopts);
    REQUIRE(main.has_value());
    REQUIRE(main->row_count() == 5);
    REQUIRE(main->at(0, 0).text == "edited");
    REQUIRE(main->at(0, 1).number == Approx(1.0));
    REQUIRE(main->at(0, 2).number == Approx(7.25));
    REQUIRE(main->at(1, 0).number == Approx(2.0));
    REQUIRE(main->at(4, 0).text == "new row");

    // 3. Formatting preserved: the cleared cell B2 was date-styled (s="1"), so it
    //    remains a styled blank in the XML rather than disappearing.
    const auto sheet1_after = excel_read_part(path, "xl/worksheets/sheet1.xml");
    REQUIRE(sheet1_after.has_value());
    REQUIRE(sheet1_after->find("r=\"B2\" s=\"1\"") != std::string::npos);
    REQUIRE(sheet1_after->find("r=\"A1\"") != std::string::npos);
    REQUIRE(sheet1_after->find("edited") != std::string::npos);
    // The original sheet's closing structure is kept.
    REQUIRE(sheet1_after->find("</sheetData></worksheet>") != std::string::npos);
    // Unedited cell B1 keeps its original XML and value.
    REQUIRE(sheet1_after->find("r=\"B1\"") != std::string::npos);

    // 4. Other sheets still read exactly as before.
    ExcelImportOptions kopts;
    kopts.sheet = "KeepMe";
    auto keep = excel_read_sheet(path, kopts);
    REQUIRE(keep.has_value());
    REQUIRE(keep->at(0, 0).text == "second sheet payload");
    REQUIRE(keep->at(0, 1).number == Approx(99.5));
    ExcelImportOptions aopts;
    aopts.sheet = "AlsoKeep";
    auto also = excel_read_sheet(path, aopts);
    REQUIRE(also.has_value());
    REQUIRE(also->at(0, 1).text == "sheet");

    // 5. Editing a non-existent sheet fails and leaves the archive untouched.
    auto after_valid_edit = excel_archive_entries(path);
    REQUIRE(after_valid_edit.has_value());
    auto bad = excel_set_cells(path, "NoSuchSheet", {{0, 0, TabularCell::from_number(1.0)}});
    REQUIRE_FALSE(bad.has_value());
    REQUIRE(bad.error().code == gs::core::ErrorCode::InvalidArgument);
    auto after_bad = excel_archive_entries(path);
    REQUIRE(after_bad.has_value());
    REQUIRE(after_bad->size() == after_valid_edit->size());
    for (std::size_t i = 0; i < after_bad->size(); ++i) {
        REQUIRE((*after_bad)[i].crc32 == (*after_valid_edit)[i].crc32);
    }

    // 6. Editing a legacy .XLS is rejected rather than silently destructive.
    const auto xls = dir / "legacy.xls";
    write_bytes(xls, std::string("\xD0\xCF\x11\xE0", 4));
    auto xls_edit = excel_set_cells(xls, "Sheet1", {{0, 0, TabularCell::from_number(1.0)}});
    REQUIRE_FALSE(xls_edit.has_value());
    REQUIRE(xls_edit.error().code == gs::core::ErrorCode::UnsupportedFormat);

    std::filesystem::remove_all(dir);
}

// ============================================================================
//  Excel: XLSM macro payload survives edits
// ============================================================================

TEST_CASE("T-030 XLSM binary parts survive non-destructive edits", "[t030][excel][xlsm]") {
    const auto dir = make_temp_dir();
    const auto path = dir / "macro.xlsm";

    TabularTable t1;
    t1.rows = {{TabularCell::from_text("vba host"), TabularCell::from_number(1.0)}};
    TabularTable t2;
    t2.rows = {{TabularCell::from_text("other"), TabularCell::from_number(2.0)}};
    ExcelNamedTable n1{"Sheet1", t1};
    ExcelNamedTable n2{"Sheet2", t2};
    std::vector<ExcelNamedTable> named{n1, n2};
    REQUIRE(excel_write_workbook(path, named, ExcelFormat::Xlsm, false).has_value());

    // Inject a fake vbaProject.bin archive member.
    {
        int err = 0;
        zip_t* za = zip_open(path.string().c_str(), 0, &err);
        REQUIRE(za != nullptr);
        const std::string payload = "\x01\x02VBA-PROJECT-BYTES\xFF\xFE";
        zip_source_t* src = zip_source_buffer(za, payload.data(), payload.size(), 0);
        zip_file_add(za, "xl/vbaProject.bin", src, ZIP_FL_ENC_UTF_8 | ZIP_FL_OVERWRITE);
        REQUIRE(zip_close(za) == 0);
    }
    REQUIRE(excel_format_from_path(path) == ExcelFormat::Xlsm);
    auto parts_before = excel_archive_entries(path);
    REQUIRE(parts_before.has_value());
    const auto vba_before = excel_read_part(path, "xl/vbaProject.bin");
    REQUIRE(vba_before.has_value());

    REQUIRE(excel_set_cells(path, "Sheet1",
                            {{0, 0, TabularCell::from_text("updated")},
                             {0, 1, TabularCell::from_number(55.0)}}).has_value());

    const auto vba_after = excel_read_part(path, "xl/vbaProject.bin");
    REQUIRE(vba_after.has_value());
    REQUIRE(*vba_after == *vba_before);

    auto parts_after = excel_archive_entries(path);
    REQUIRE(parts_after.has_value());
    const auto* s2_before = find_entry(*parts_before, "xl/worksheets/sheet2.xml");
    const auto* s2_after = find_entry(*parts_after, "xl/worksheets/sheet2.xml");
    REQUIRE(s2_before != nullptr);
    REQUIRE(s2_after != nullptr);
    REQUIRE(s2_before->crc32 == s2_after->crc32);

    ExcelImportOptions o;
    o.sheet = "Sheet1";
    auto read = excel_read_sheet(path, o);
    REQUIRE(read.has_value());
    REQUIRE(read->at(0, 0).text == "updated");
    REQUIRE(read->at(0, 1).number == Approx(55.0));

    std::filesystem::remove_all(dir);
}

// ============================================================================
//  Excel: multi-sheet validation + legacy .XLS (BIFF) read
// ============================================================================

TEST_CASE("T-030 Excel sheet-name validation and BIFF .XLS read", "[t030][excel]") {
    const auto dir = make_temp_dir();
    const auto path = dir / "validate.xlsx";

    TabularTable t;
    t.rows = {{TabularCell::from_number(1.0)}};

    // Empty / too-long / duplicate names are rejected.
    {
        std::vector<ExcelNamedTable> empty;
        REQUIRE_FALSE(excel_write_workbook(path, empty).has_value());
    }
    {
        ExcelNamedTable a{"", t};
        std::vector<ExcelNamedTable> v{a};
        REQUIRE_FALSE(excel_write_workbook(path, v).has_value());
    }
    {
        ExcelNamedTable a{std::string(32, 'A'), t};
        std::vector<ExcelNamedTable> v{a};
        REQUIRE_FALSE(excel_write_workbook(path, v).has_value());
    }
    {
        ExcelNamedTable a{"Dup", t};
        ExcelNamedTable b{"dup", t};
        std::vector<ExcelNamedTable> v{a, b};
        auto r = excel_write_workbook(path, v);
        REQUIRE_FALSE(r.has_value());
        REQUIRE(r.error().code == gs::core::ErrorCode::InvalidArgument);
    }
    {
        ExcelNamedTable a{"Bad/Name", t};
        std::vector<ExcelNamedTable> v{a};
        REQUIRE_FALSE(excel_write_workbook(path, v).has_value());
    }
    REQUIRE_FALSE(std::filesystem::exists(path));

    // Legacy .XLS written through the BIFF8 writer is readable as .xls.
    const auto xls_path = dir / "legacy_read.xls";
    TabularTable biff_src;
    biff_src.rows = {
        {TabularCell::from_text("Borehole"), TabularCell::from_number(12.5)},
        {TabularCell::from_text("Borehole2"), TabularCell::from_number(-3.0)},
    };
    auto biff = write_biff8(biff_src);
    REQUIRE(biff.has_value());
    write_bytes(xls_path, std::string(reinterpret_cast<const char*>(biff->data()), biff->size()));

    auto xls_read = excel_read_sheet(xls_path);
    REQUIRE(xls_read.has_value());
    REQUIRE(xls_read->row_count() == 2);
    REQUIRE(xls_read->at(0, 0).text == "Borehole");
    REQUIRE(xls_read->at(0, 1).number == Approx(12.5));
    REQUIRE(xls_read->at(1, 1).number == Approx(-3.0));

    // Non-existent file gives FileNotFound.
    auto missing = excel_read_sheet(dir / "nope.xlsx");
    REQUIRE_FALSE(missing.has_value());
    REQUIRE(missing.error().code == gs::core::ErrorCode::FileNotFound);

    std::filesystem::remove_all(dir);
}

// ============================================================================
//  DB: SQLite import, snapshot, and keychain-backed spec
// ============================================================================

TEST_CASE("T-030 Keychain storage: no plaintext secrets in spec or JSON", "[t030][db][keychain]") {
    MemoryKeychain mem;
    DbConnectionSpec spec;
    spec.backend = DbBackend::Postgres;
    spec.host = "localhost";
    spec.port = 5432;
    spec.database = "survey";
    spec.user = "geologist";

    // Store the password via the keychain; spec references it only.
    auto stored = db_spec_with_keychain_password(spec, "gs_test_service", "geologist",
                                                 "s3cr3t-pw", mem);
    REQUIRE(stored.has_value());
    REQUIRE(stored->keychain_service == "gs_test_service");
    REQUIRE(stored->keychain_account == "geologist");
    REQUIRE(stored->has_keychain_ref());

    // JSON never contains the secret.
    auto json = db_spec_to_json(*stored);
    REQUIRE(json.has_value());
    REQUIRE(json->find("s3cr3t-pw") == std::string::npos);
    REQUIRE(json->find("password") == std::string::npos);
    REQUIRE(json->find("keychain_service") != std::string::npos);

    // Round-trip JSON back into a spec.
    auto parsed = db_spec_from_json(*json);
    REQUIRE(parsed.has_value());
    REQUIRE(parsed->backend == DbBackend::Postgres);
    REQUIRE(parsed->host == "localhost");
    REQUIRE(parsed->port == 5432);
    REQUIRE(parsed->database == "survey");
    REQUIRE(parsed->keychain_service == "gs_test_service");

    // Resolution pulls the secret from the keychain, not the spec.
    auto target = db_resolve_target(*stored, mem);
    REQUIRE(target.has_value());
    REQUIRE(target->password == "s3cr3t-pw");
    REQUIRE(target->connection_string.find("s3cr3t-pw") == std::string::npos);
    REQUIRE(target->connection_string.find("host='localhost'") != std::string::npos);
    REQUIRE(target->connection_string.find("dbname='survey'") != std::string::npos);

    // MemoryKeychain load/erase contract.
    auto loaded = mem.load("gs_test_service", "geologist");
    REQUIRE(loaded.has_value());
    REQUIRE(*loaded == "s3cr3t-pw");
    REQUIRE(mem.size() == 1);
    REQUIRE(mem.erase("gs_test_service", "geologist").has_value());
    REQUIRE(mem.size() == 0);
    auto gone = mem.load("gs_test_service", "geologist");
    REQUIRE_FALSE(gone.has_value());
    REQUIRE(gone.error().code == gs::core::ErrorCode::FileNotFound);

    // Reject plaintext secrets and .udl files outright.
    auto with_pw = db_spec_from_json(
        R"({"backend":"postgres","host":"h","password":"plain"})");
    REQUIRE_FALSE(with_pw.has_value());
    REQUIRE(with_pw.error().code == gs::core::ErrorCode::InvalidArgument);

    auto with_pwd = db_spec_from_json(R"({"backend":"odbc","pwd":"plain"})");
    REQUIRE_FALSE(with_pwd.has_value());

    auto udl = db_spec_from_json(
        R"({"backend":"odbc","sqlite_path":"C:/data/legacy.udl"})");
    REQUIRE_FALSE(udl.has_value());
    REQUIRE(udl.error().code == gs::core::ErrorCode::InvalidArgument);
    REQUIRE((udl.error().message.find("udl") != std::string::npos ||
             udl.error().message.find(".udl") != std::string::npos));

    auto udl_cs = db_spec_from_json(
        R"({"backend":"odbc","connection_string":"FileDSN=C:/legacy.udl;Password=x"})");
    REQUIRE_FALSE(udl_cs.has_value());

    auto udl_extra = db_spec_from_json(
        R"({"backend":"odbc","driver":"SQLite3","extra_options":"UID=a;PWD=b"})");
    REQUIRE_FALSE(udl_extra.has_value());

    // Spec with extra_options carrying a password cannot be serialised.
    DbConnectionSpec leaky;
    leaky.backend = DbBackend::Odbc;
    leaky.extra_options = "UID=u;PWD=leak";
    auto leaky_json = db_spec_to_json(leaky);
    REQUIRE_FALSE(leaky_json.has_value());
    REQUIRE(leaky_json.error().code == gs::core::ErrorCode::InvalidArgument);

    // Unknown backend rejected.
    auto unknown = db_spec_from_json(R"({"backend":"oracle"})");
    REQUIRE_FALSE(unknown.has_value());
    REQUIRE(unknown.error().code == gs::core::ErrorCode::UnsupportedFormat);
}

TEST_CASE("T-030 OS keychain round-trip (Windows Credential Manager)", "[t030][db][keychain][os]") {
    KeychainStore& kc = os_keychain();
    REQUIRE(kc.available());
    const std::string service = "GS_T030_UNIT_TEST";
    const std::string account = "agent_test_account";
    const std::string secret = "pw-T030-os-keychain";

    // Use a unique per-run account to avoid clobbering anything real.
    const std::string run_account = account + "_" +
        std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());

    auto stored = kc.store(service, run_account, secret);
    REQUIRE(stored.has_value());

    auto loaded = kc.load(service, run_account);
    REQUIRE(loaded.has_value());
    REQUIRE(*loaded == secret);

    auto erased = kc.erase(service, run_account);
    REQUIRE(erased.has_value());

    auto missing = kc.load(service, run_account);
    REQUIRE_FALSE(missing.has_value());
    REQUIRE(missing.error().code == gs::core::ErrorCode::FileNotFound);

    // The active keychain defaults to the OS one and can be swapped.
    REQUIRE(active_keychain() == &os_keychain());
    MemoryKeychain mem;
    set_active_keychain(&mem);
    REQUIRE(active_keychain() == &mem);
    set_active_keychain(nullptr);
    REQUIRE(active_keychain() == &os_keychain());
}

TEST_CASE("T-030 SQLite DB snapshot import & read-back", "[t030][db][sqlite]") {
    const auto dir = make_temp_dir();
    const auto src_path = dir / "source.sqlite";

    {
        sqlite3* db = nullptr;
        REQUIRE(sqlite3_open(src_path.string().c_str(), &db) == SQLITE_OK);
        const char* ddl =
            "CREATE TABLE samples (site TEXT, x REAL, y REAL, sampled TEXT);"
            "INSERT INTO samples VALUES ('Alpha', 10.5, 20.25, '2025-01-01 08:30:00');"
            "INSERT INTO samples VALUES ('Beta', -3.5, 4.0, '2025-06-15 12:00:00');"
            "INSERT INTO samples VALUES ('Gamma', NULL, 7.75, NULL);"
            "CREATE TABLE meta (key TEXT, value TEXT);"
            "INSERT INTO meta VALUES ('project', 'T-030');";
        char* errmsg = nullptr;
        REQUIRE(sqlite3_exec(db, ddl, nullptr, nullptr, &errmsg) == SQLITE_OK);
        if (errmsg) sqlite3_free(errmsg);
        sqlite3_close(db);
    }

    DbConnectionSpec spec;
    spec.backend = DbBackend::Sqlite;
    spec.sqlite_path = src_path.string();

    // 1. Direct SQLite import via spec.
    DbImportOptions opts;
    auto table = db_import_table(spec, "SELECT site, x, y, sampled FROM samples ORDER BY site", opts);
    REQUIRE(table.has_value());
    REQUIRE(table->headers.size() == 4);
    REQUIRE(table->headers[0] == "site");
    REQUIRE(table->row_count() == 3);
    REQUIRE(table->at(0, 0).text == "Alpha");
    REQUIRE(table->at(0, 1).number == Approx(10.5));
    REQUIRE(table->at(1, 0).text == "Beta");
    REQUIRE(table->at(1, 1).number == Approx(-3.5));
    REQUIRE(table->at(2, 1).is_blank());
    REQUIRE(table->at(2, 2).number == Approx(7.75));
    // DATE/TIMESTAMP-declared text is converted to DateTime when parse_dates.
    REQUIRE(table->at(0, 3).is_datetime());
    REQUIRE(table->at(1, 3).is_datetime());

    // 2. Import via path convenience overload.
    auto via_path = db_import_sqlite(src_path, "SELECT value FROM meta", opts);
    REQUIRE(via_path.has_value());
    REQUIRE(via_path->row_count() == 1);
    REQUIRE(via_path->at(0, 0).text == "T-030");

    // 3. max_rows and prepare-error handling.
    DbImportOptions limited;
    limited.max_rows = 1;
    auto one = db_import_sqlite(src_path, "SELECT site FROM samples ORDER BY site", limited);
    REQUIRE(one.has_value());
    REQUIRE(one->row_count() == 1);
    auto bad_sql = db_import_sqlite(src_path, "SELECT * FROM does_not_exist", opts);
    REQUIRE_FALSE(bad_sql.has_value());
    REQUIRE(bad_sql.error().code == gs::core::ErrorCode::ParseError);
    auto empty_sql = db_import_sqlite(src_path, "   ", opts);
    REQUIRE_FALSE(empty_sql.has_value());
    REQUIRE(empty_sql.error().code == gs::core::ErrorCode::InvalidArgument);

    // 4. Snapshot write: copy both tables into a portable SQLite snapshot file.
    const auto snapshot_path = dir / "snapshot.sqlite";
    std::vector<DbSnapshotItem> items = {
        {"samples", "SELECT site, x, y, sampled FROM samples ORDER BY site"},
        {"meta", "SELECT key, value FROM meta"},
    };
    auto written = db_snapshot_write_sqlite(spec, items, snapshot_path);
    REQUIRE(written.has_value());
    REQUIRE(*written == 2);

    // List tables in the snapshot.
    auto tables = db_sqlite_list_tables(snapshot_path);
    REQUIRE(tables.has_value());
    REQUIRE(std::find(tables->begin(), tables->end(), "samples") != tables->end());
    REQUIRE(std::find(tables->begin(), tables->end(), "meta") != tables->end());

    // Read the snapshot table back.
    auto snap_samples = db_snapshot_read_sqlite(snapshot_path, "samples", opts);
    REQUIRE(snap_samples.has_value());
    REQUIRE(snap_samples->headers.size() == 4);
    REQUIRE(snap_samples->row_count() == 3);
    REQUIRE(snap_samples->at(0, 0).text == "Alpha");
    REQUIRE(snap_samples->at(0, 1).number == Approx(10.5));
    REQUIRE(snap_samples->at(1, 0).text == "Beta");
    REQUIRE(snap_samples->at(1, 2).number == Approx(4.0));
    REQUIRE(snap_samples->at(2, 0).text == "Gamma");
    REQUIRE(snap_samples->at(2, 2).number == Approx(7.75));

    // Snapshot read rejects a missing table.
    auto no_table = db_snapshot_read_sqlite(snapshot_path, "not_there", opts);
    REQUIRE_FALSE(no_table.has_value());
    REQUIRE(no_table.error().code == gs::core::ErrorCode::FileNotFound);

    // Snapshot write rejects empty item list.
    std::vector<DbSnapshotItem> none;
    auto no_items = db_snapshot_write_sqlite(spec, none, snapshot_path);
    REQUIRE_FALSE(no_items.has_value());
    REQUIRE(no_items.error().code == gs::core::ErrorCode::InvalidArgument);

    // Snapshot write rejects an empty table name.
    std::vector<DbSnapshotItem> badname = {{"", "SELECT 1"}};
    auto bad_name = db_snapshot_write_sqlite(spec, badname, snapshot_path);
    REQUIRE_FALSE(bad_name.has_value());

    // Cancellation is honoured.
    gs::core::JobContext job;
    job.request_cancel();
    auto cancelled = db_import_table(spec, "SELECT * FROM samples", opts, &job);
    REQUIRE_FALSE(cancelled.has_value());
    REQUIRE(cancelled.error().code == gs::core::ErrorCode::Cancelled);

    // Spec file save/load round-trip (no secret in the file).
    const auto spec_path = dir / "db_spec.json";
    REQUIRE(db_spec_save(spec_path, spec).has_value());
    auto loaded_spec = db_spec_load(spec_path);
    REQUIRE(loaded_spec.has_value());
    REQUIRE(loaded_spec->backend == DbBackend::Sqlite);
    REQUIRE(loaded_spec->sqlite_path == spec.sqlite_path);
    const std::string raw = read_bytes(spec_path);
    REQUIRE(raw.find("password") == std::string::npos);

    // Missing database file -> FileNotFound.
    DbConnectionSpec missing_spec;
    missing_spec.backend = DbBackend::Sqlite;
    missing_spec.sqlite_path = (dir / "no_such.sqlite").string();
    auto missing_db = db_import_table(missing_spec, "SELECT 1", opts);
    REQUIRE_FALSE(missing_db.has_value());
    REQUIRE(missing_db.error().code == gs::core::ErrorCode::FileNotFound);

    // ODBC spec pointing at SQLite is rejected if no driver present; either way
    // it must not crash and must return a Result.
    DbConnectionSpec odbc;
    odbc.backend = DbBackend::Odbc;
    odbc.driver = "NonexistentDriver_{{T030}}";
    odbc.database = "nowhere";
    auto odbc_res = db_import_table(odbc, "SELECT 1", opts);
    REQUIRE_FALSE(odbc_res.has_value());

    std::filesystem::remove_all(dir);
}

// ============================================================================
//  Regression F-03: self-closing <sheetData/> edit & bounded <cellXfs> parsing
// ============================================================================

TEST_CASE("T-030 Editing empty self-closing <sheetData/> produces valid OpenXML",
          "[t030][excel][nondestructive]") {
    const auto dir = make_temp_dir();
    const auto path = dir / "empty_sheetdata.xlsx";

    const std::string ct =
        "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>"
        "<Types xmlns=\"http://schemas.openxmlformats.org/package/2006/content-types\">"
        "<Default Extension=\"rels\" ContentType=\"application/vnd.openxmlformats-package.relationships+xml\"/>"
        "<Default Extension=\"xml\" ContentType=\"application/xml\"/>"
        "<Override PartName=\"/xl/workbook.xml\" ContentType=\"application/vnd.openxmlformats-officedocument.spreadsheetml.sheet.main+xml\"/>"
        "<Override PartName=\"/xl/worksheets/sheet1.xml\" ContentType=\"application/vnd.openxmlformats-officedocument.spreadsheetml.worksheet+xml\"/>"
        "<Override PartName=\"/xl/worksheets/sheet2.xml\" ContentType=\"application/vnd.openxmlformats-officedocument.spreadsheetml.worksheet+xml\"/>"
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
        "<sheets>"
        "<sheet name=\"Empty\" sheetId=\"1\" r:id=\"rId1\"/>"
        "<sheet name=\"EmptyAttr\" sheetId=\"2\" r:id=\"rId2\"/>"
        "</sheets></workbook>";
    const std::string wb_rels =
        "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>"
        "<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\">"
        "<Relationship Id=\"rId1\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/worksheet\" Target=\"worksheets/sheet1.xml\"/>"
        "<Relationship Id=\"rId2\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/worksheet\" Target=\"worksheets/sheet2.xml\"/>"
        "</Relationships>";
    const std::string sheet1 =
        "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>"
        "<worksheet xmlns=\"http://schemas.openxmlformats.org/spreadsheetml/2006/main\">"
        "<sheetData/>"
        "</worksheet>";
    const std::string sheet2 =
        "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>"
        "<x:worksheet xmlns:x=\"http://schemas.openxmlformats.org/spreadsheetml/2006/main\">"
        "<x:sheetData xml:space=\"preserve\" />"
        "</x:worksheet>";

    {
        int err = 0;
        zip_t* za = zip_open(path.string().c_str(), ZIP_CREATE | ZIP_TRUNCATE, &err);
        REQUIRE(za != nullptr);
        auto put = [&](const char* name, const std::string& data) {
            zip_source_t* src = zip_source_buffer(za, data.data(), data.size(), 0);
            zip_file_add(za, name, src, ZIP_FL_ENC_UTF_8 | ZIP_FL_OVERWRITE);
        };
        put("[Content_Types].xml", ct);
        put("_rels/.rels", rels);
        put("xl/workbook.xml", wb);
        put("xl/_rels/workbook.xml.rels", wb_rels);
        put("xl/worksheets/sheet1.xml", sheet1);
        put("xl/worksheets/sheet2.xml", sheet2);
        REQUIRE(zip_close(za) == 0);
    }

    // Edit bare <sheetData/>
    REQUIRE(excel_set_cells(path, "Empty",
                            {{0, 0, TabularCell::from_text("hello")},
                             {1, 1, TabularCell::from_number(42.5)}}).has_value());
    const auto s1_xml = excel_read_part(path, "xl/worksheets/sheet1.xml");
    REQUIRE(s1_xml.has_value());
    REQUIRE(s1_xml->find("<sheetData>>") == std::string::npos);
    REQUIRE(s1_xml->find("<sheetData><row") != std::string::npos);
    REQUIRE(s1_xml->find("</sheetData></worksheet>") != std::string::npos);

    ExcelImportOptions o1;
    o1.sheet = "Empty";
    auto r1 = excel_read_sheet(path, o1);
    REQUIRE(r1.has_value());
    REQUIRE(r1->row_count() == 2);
    REQUIRE(r1->at(0, 0).text == "hello");
    REQUIRE(r1->at(1, 1).number == Approx(42.5));

    // Edit prefixed & attributed <x:sheetData xml:space="preserve" />
    REQUIRE(excel_set_cells(path, "EmptyAttr",
                            {{0, 0, TabularCell::from_number(7.0)}}).has_value());
    const auto s2_xml = excel_read_part(path, "xl/worksheets/sheet2.xml");
    REQUIRE(s2_xml.has_value());
    REQUIRE(s2_xml->find("<x:sheetData xml:space=\"preserve\"><x:row") != std::string::npos);
    REQUIRE(s2_xml->find("</x:sheetData></x:worksheet>") != std::string::npos);

    ExcelImportOptions o2;
    o2.sheet = "EmptyAttr";
    auto r2 = excel_read_sheet(path, o2);
    REQUIRE(r2.has_value());
    REQUIRE(r2->row_count() == 1);
    REQUIRE(r2->at(0, 0).number == Approx(7.0));

    std::filesystem::remove_all(dir);
}

TEST_CASE("T-030 parse_styles bounds <cellXfs> at </cellXfs> and ignores subsequent <xf>",
          "[t030][excel]") {
    const auto dir = make_temp_dir();
    const auto path = dir / "styles_order.xlsx";

    const std::string ct =
        "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>"
        "<Types xmlns=\"http://schemas.openxmlformats.org/package/2006/content-types\">"
        "<Default Extension=\"rels\" ContentType=\"application/vnd.openxmlformats-package.relationships+xml\"/>"
        "<Default Extension=\"xml\" ContentType=\"application/xml\"/>"
        "<Override PartName=\"/xl/workbook.xml\" ContentType=\"application/vnd.openxmlformats-officedocument.spreadsheetml.sheet.main+xml\"/>"
        "<Override PartName=\"/xl/worksheets/sheet1.xml\" ContentType=\"application/vnd.openxmlformats-officedocument.spreadsheetml.worksheet+xml\"/>"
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
        "<sheets><sheet name=\"S1\" sheetId=\"1\" r:id=\"rId1\"/></sheets></workbook>";
    const std::string wb_rels =
        "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>"
        "<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\">"
        "<Relationship Id=\"rId1\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/worksheet\" Target=\"worksheets/sheet1.xml\"/>"
        "<Relationship Id=\"rId2\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/styles\" Target=\"styles.xml\"/>"
        "</Relationships>";
    // cellXfs contains only a single General xf (index 0, numFmtId="0").
    // A subsequent <cellStyleXfs> contains a date xf (numFmtId="14") that must NOT
    // leak into xf_num_fmt at index 1.
    const std::string styles =
        "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>"
        "<styleSheet xmlns=\"http://schemas.openxmlformats.org/spreadsheetml/2006/main\">"
        "<cellXfs count=\"1\">"
        "<xf numFmtId=\"0\" fontId=\"0\" fillId=\"0\" borderId=\"0\" xfId=\"0\"/>"
        "</cellXfs>"
        "<cellStyleXfs count=\"1\">"
        "<xf numFmtId=\"14\" fontId=\"0\" fillId=\"0\" borderId=\"0\"/>"
        "</cellStyleXfs>"
        "</styleSheet>";
    // Also place a stray <c> element inside <extLst> after </sheetData> to verify
    // parse_sheet_xml stops at </sheetData>.
    const std::string sheet1 =
        "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>"
        "<worksheet xmlns=\"http://schemas.openxmlformats.org/spreadsheetml/2006/main\">"
        "<sheetData>"
        "<row r=\"1\"><c r=\"A1\" s=\"1\"><v>45658</v></c></row>"
        "</sheetData>"
        "<extLst><ext><c r=\"B1\"><v>999</v></c></ext></extLst>"
        "</worksheet>";

    {
        int err = 0;
        zip_t* za = zip_open(path.string().c_str(), ZIP_CREATE | ZIP_TRUNCATE, &err);
        REQUIRE(za != nullptr);
        auto put = [&](const char* name, const std::string& data) {
            zip_source_t* src = zip_source_buffer(za, data.data(), data.size(), 0);
            zip_file_add(za, name, src, ZIP_FL_ENC_UTF_8 | ZIP_FL_OVERWRITE);
        };
        put("[Content_Types].xml", ct);
        put("_rels/.rels", rels);
        put("xl/workbook.xml", wb);
        put("xl/_rels/workbook.xml.rels", wb_rels);
        put("xl/styles.xml", styles);
        put("xl/worksheets/sheet1.xml", sheet1);
        REQUIRE(zip_close(za) == 0);
    }

    ExcelImportOptions opts;
    opts.sheet = "S1";
    opts.detect_dates = true;
    auto read = excel_read_sheet(path, opts);
    REQUIRE(read.has_value());
    REQUIRE(read->row_count() == 1);
    // Stray <c r="B1"> outside </sheetData> must not be read.
    REQUIRE(read->col_count() == 1);
    // Style index 1 is out of range of <cellXfs> (count 1) and must NOT inherit
    // numFmtId="14" from the subsequent <cellStyleXfs>.
    REQUIRE(read->at(0, 0).is_number());
    REQUIRE_FALSE(read->at(0, 0).is_datetime());
    REQUIRE(read->at(0, 0).number == Approx(45658.0));

    std::filesystem::remove_all(dir);
}
