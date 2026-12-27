// =============================================================================
//  tests/unit/test_t-029.cpp — Tabular ASCII/CSV/DAT/TXT/SLK/DBF & Clipboard
//  Codec Tests (Task T-029, Spec Ch. 3)
// =============================================================================

#include "../../libs/gs_io/src/tabular_text.hpp"
#include "../../libs/gs_mathtext/src/datetime_format.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <chrono>
#include <filesystem>
#include <string>
#include <vector>
#include <span>

using Catch::Approx;
using namespace gs::io;

namespace {

std::filesystem::path make_temp_dir() {
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    std::filesystem::path p = std::filesystem::temp_directory_path() / ("gs_t029_" + std::to_string(stamp));
    std::filesystem::create_directories(p);
    return p;
}

}  // namespace

TEST_CASE("T-029 Multi-delimiter, text qualifiers, European comma-decimal & FixedWidth", "[t029][io]") {
    // 1. Multi-delimiter + consecutive collapse (Surfer DAT style) + comments + header
    const std::string dat =
        "# survey data\n"
        "X   Y\tZ;Label\n"
        "  10.5   20.25\t30.0;\"Alpha, \"\"Beta\"\"\"\n"
        "  40.0   50.0  -1.5D+02;'007'\n";

    TabularImportOptions opts;
    opts.delimiters = " \t;";
    opts.treat_consecutive_delimiters_as_one = true;
    opts.has_header_row = true;
    opts.comment_prefixes = "#";

    auto t = parse_delimited_text(dat, opts);
    REQUIRE(t.has_value());
    REQUIRE(t->headers == std::vector<std::string>{"X", "Y", "Z", "Label"});
    REQUIRE(t->row_count() == 2);
    REQUIRE(t->at(0, 0).number == Approx(10.5));
    REQUIRE(t->at(0, 2).number == Approx(30.0));
    REQUIRE(t->at(0, 3).is_text());
    REQUIRE(t->at(0, 3).text == "Alpha, \"Beta\"");
    REQUIRE(t->at(1, 2).number == Approx(-150.0));
    // Leading apostrophe forces text
    REQUIRE(t->at(1, 3).is_text());
    REQUIRE(t->at(1, 3).text == "007'");

    // 2. European locale: ';' delimiter, ',' decimal, '.' thousands
    const std::string eu = "1.234,56;-98.765,432;\"1.234,56\"\n";
    TabularImportOptions eu_opts;
    eu_opts.delimiters = ";";
    eu_opts.decimal_separator = ',';
    eu_opts.thousands_separator = '.';
    auto teu = parse_delimited_text(eu, eu_opts);
    REQUIRE(teu.has_value());
    REQUIRE(teu->at(0, 0).is_number());
    REQUIRE(teu->at(0, 0).number == Approx(1234.56));
    REQUIRE(teu->at(0, 1).number == Approx(-98765.432));
    // Qualified field stays Text (not coerced to number)
    REQUIRE(teu->at(0, 2).is_text());
    REQUIRE(teu->at(0, 2).text == "1.234,56");

    // 3. Fixed-width mode
    const std::string fw =
        "ID    EASTING   NORTHING  ELEV\n"
        "BH01  500123.4  4400567.8 1234\n"
        "BH02  500999.0  4401000.5  987\n";
    TabularImportOptions fw_opts;
    fw_opts.mode = TabularImportMode::FixedWidth;
    fw_opts.fixed_widths = {6, 10, 10, 6};
    fw_opts.has_header_row = true;
    auto tfw = parse_fixed_width_text(fw, fw_opts);
    REQUIRE(tfw.has_value());
    REQUIRE(tfw->headers == std::vector<std::string>{"ID", "EASTING", "NORTHING", "ELEV"});
    REQUIRE(tfw->row_count() == 2);
    REQUIRE(tfw->at(0, 0).text == "BH01");
    REQUIRE(tfw->at(0, 1).number == Approx(500123.4));
    REQUIRE(tfw->at(1, 3).number == Approx(987.0));
}

TEST_CASE("T-029 All 6 D/M/Y date orders parse accurately to serial days", "[t029][io][datetime]") {
    const auto expected = gs::mathtext::civil_to_serial({2026, 7, 25, 14, 30, 0, 0}).value();

    struct Case { DateOrder order; const char* text; };
    const Case cases[6] = {
        {DateOrder::MDY, "07/25/2026 2:30:00 PM"},
        {DateOrder::DMY, "25/07/2026 14:30:00"},
        {DateOrder::YMD, "2026-07-25 14:30:00"},
        {DateOrder::YDM, "2026.25.07 14:30:00"},
        {DateOrder::MYD, "07-2026-25 14:30:00"},
        {DateOrder::DYM, "25/2026/07 14:30:00"},
    };
    for (const auto& c : cases) {
        auto parsed = parse_locale_datetime(c.text, c.order);
        REQUIRE(parsed.has_value());
        REQUIRE(*parsed == Approx(expected).margin(1e-9));
    }
}

TEST_CASE("T-029 SYLK (.slk) and dBASE III (.dbf) round-trips + file auto-detect", "[t029][io]") {
    TabularTable src;
    src.headers = {"Station", "Value", "ObsDate"};
    const double d1 = gs::mathtext::civil_to_serial({2026, 3, 15, 0, 0, 0, 0}).value();
    const double d2 = gs::mathtext::civil_to_serial({2026, 11, 2, 0, 0, 0, 0}).value();
    src.rows = {
        {TabularCell::from_text("S;01"), TabularCell::from_number(123.45), TabularCell::from_datetime(d1)},
        {TabularCell::from_text("S-02"), TabularCell::from_number(-9.25),  TabularCell::from_datetime(d2)},
    };

    // SYLK memory round-trip (with escaped semicolon)
    auto slk = write_sylk(src);
    REQUIRE(slk.has_value());
    TabularImportOptions slk_opts;
    slk_opts.has_header_row = true;
    auto from_slk = parse_sylk(*slk, slk_opts);
    REQUIRE(from_slk.has_value());
    REQUIRE(from_slk->headers == src.headers);
    REQUIRE(from_slk->at(0, 0).text == "S;01");
    REQUIRE(from_slk->at(0, 1).number == Approx(123.45));
    REQUIRE(from_slk->at(1, 1).number == Approx(-9.25));

    // dBASE III binary round-trip (including Date field and deleted record skipping)
    auto dbf_bytes = write_dbf(src);
    REQUIRE(dbf_bytes.has_value());
    auto from_dbf = parse_dbf(*dbf_bytes);
    REQUIRE(from_dbf.has_value());
    REQUIRE(from_dbf->headers == src.headers);
    REQUIRE(from_dbf->row_count() == 2);
    REQUIRE(from_dbf->at(0, 0).text == "S;01");
    REQUIRE(from_dbf->at(0, 1).number == Approx(123.45).margin(1e-5));
    REQUIRE(from_dbf->at(0, 2).is_datetime());
    REQUIRE(from_dbf->at(0, 2).number == Approx(d1).margin(1e-9));
    REQUIRE(from_dbf->at(1, 2).number == Approx(d2).margin(1e-9));

    // File auto-detect round-trips (.csv, .slk, .dbf)
    const auto dir = make_temp_dir();
    for (const char* name : {"sample.csv", "sample.slk", "sample.dbf"}) {
        const auto p = dir / name;
        REQUIRE(write_tabular_file(p, src).has_value());
        TabularImportOptions ro;
        ro.has_header_row = true;
        auto back = read_tabular_file(p, ro);
        REQUIRE(back.has_value());
        REQUIRE(back->row_count() == 2);
        REQUIRE(back->at(0, 1).number == Approx(123.45).margin(1e-5));
    }
    std::filesystem::remove_all(dir);
}

TEST_CASE("T-029 Clipboard auto-detection: BIFF8 binary, SYLK, and TSV", "[t029][io][clipboard]") {
    TabularTable src;
    src.rows = {
        {TabularCell::from_text("SiteA"), TabularCell::from_number(10.25)},
        {TabularCell::from_text("SiteB"), TabularCell::from_number(-42.5)},
    };

    // 1. BIFF8 binary clipboard
    auto biff = write_biff8(src);
    REQUIRE(biff.has_value());
    auto from_biff = parse_clipboard_data(*biff);
    REQUIRE(from_biff.has_value());
    REQUIRE(from_biff->format == TabularFormat::Biff);
    REQUIRE(from_biff->row_count() == 2);
    REQUIRE(from_biff->at(0, 0).text == "SiteA");
    REQUIRE(from_biff->at(0, 1).number == Approx(10.25));
    REQUIRE(from_biff->at(1, 1).number == Approx(-42.5));

    // 2. SYLK clipboard
    auto slk = write_sylk(src);
    REQUIRE(slk.has_value());
    std::span<const uint8_t> slk_bytes(reinterpret_cast<const uint8_t*>(slk->data()), slk->size());
    auto from_slk = parse_clipboard_data(slk_bytes);
    REQUIRE(from_slk.has_value());
    REQUIRE(from_slk->format == TabularFormat::Sylk);
    REQUIRE(from_slk->at(1, 0).text == "SiteB");

    // 3. TSV clipboard
    const std::string tsv = "SiteA\t10.25\nSiteB\t-42.5\n";
    std::span<const uint8_t> tsv_bytes(reinterpret_cast<const uint8_t*>(tsv.data()), tsv.size());
    auto from_tsv = parse_clipboard_data(tsv_bytes);
    REQUIRE(from_tsv.has_value());
    REQUIRE(from_tsv->format == TabularFormat::Tsv);
    REQUIRE(from_tsv->at(0, 1).number == Approx(10.25));
    REQUIRE(from_tsv->at(1, 1).number == Approx(-42.5));
}
