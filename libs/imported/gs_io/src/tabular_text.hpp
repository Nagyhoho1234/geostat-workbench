#pragma once
// =============================================================================
//  gs_io/tabular_text.hpp — Tabular ASCII / CSV / DAT / TXT / SLK / DBF &
//  Clipboard (TSV / SYLK / BIFF) Codec (Task T-029, Spec Ch. 3)
//
//  Implements Surfer Ch. 3 "Data Import Options":
//    * Delimited mode: multi-delimiter sets (comma, tab, space, semicolon,
//      custom), consecutive-delimiter collapsing, text qualifiers ('"', '\''),
//      quoted multiline fields, comment skipping, header row extraction.
//    * Fixed-width mode: explicit column widths / break positions.
//    * Locale coercion: dot or comma decimal separator, thousands separator,
//      Fortran d/D exponents, leading apostrophe forced text.
//    * All 6 Date/Time D/M/Y orders (MDY, DMY, YMD, YDM, MYD, DYM) + ISO-8601,
//      converting to 1899-12-30 serial days via gs::mathtext (T-015).
//    * SYLK (.slk) full read/write with sticky X/Y addressing.
//    * dBASE III/IV (.dbf) binary read/write (C, N, F, L, D fields, deleted
//      record filtering).
//    * Clipboard parser & BIFF8 encoder (TSV, SYLK, BIFF5/BIFF8 binary).
// =============================================================================

#include <gs/core/types.hpp>

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>
#include <utility>

namespace gs::io {

enum class TabularFormat : uint8_t {
    Auto = 0,
    Csv,
    Tsv,
    Dat,
    Txt,
    FixedWidth,
    Sylk,
    Dbf,
    Biff,
};

enum class TabularImportMode : uint8_t {
    Delimited = 0,
    FixedWidth = 1,
};

/// All 6 permutations of Day / Month / Year date parsing orders (Ch. 3).
enum class DateOrder : uint8_t {
    MDY = 0,
    DMY = 1,
    YMD = 2,
    YDM = 3,
    MYD = 4,
    DYM = 5,
};

enum class TabularCellType : uint8_t {
    Blank = 0,
    Number = 1,
    Text = 2,
    DateTime = 3,
};

struct TabularCell {
    TabularCellType type{TabularCellType::Blank};
    double number{0.0};   ///< Number value, or DateTime serial days (1899-12-30 epoch).
    std::string text;     ///< Text payload when type == Text.

    [[nodiscard]] static TabularCell blank() noexcept { return TabularCell{}; }
    [[nodiscard]] static TabularCell from_number(double v) noexcept {
        TabularCell c;
        c.type = TabularCellType::Number;
        c.number = v;
        return c;
    }
    [[nodiscard]] static TabularCell from_text(std::string s) {
        TabularCell c;
        c.type = TabularCellType::Text;
        c.text = std::move(s);
        return c;
    }
    [[nodiscard]] static TabularCell from_datetime(double serial_days) noexcept {
        TabularCell c;
        c.type = TabularCellType::DateTime;
        c.number = serial_days;
        return c;
    }

    [[nodiscard]] bool is_blank() const noexcept { return type == TabularCellType::Blank; }
    [[nodiscard]] bool is_number() const noexcept { return type == TabularCellType::Number; }
    [[nodiscard]] bool is_text() const noexcept { return type == TabularCellType::Text; }
    [[nodiscard]] bool is_datetime() const noexcept { return type == TabularCellType::DateTime; }

    bool operator==(const TabularCell&) const = default;
};

struct TabularTable {
    std::vector<std::string> headers;
    std::vector<std::vector<TabularCell>> rows;
    TabularFormat format{TabularFormat::Csv};

    [[nodiscard]] std::size_t row_count() const noexcept { return rows.size(); }
    [[nodiscard]] std::size_t col_count() const noexcept {
        std::size_t cols = headers.size();
        for (const auto& r : rows) {
            if (r.size() > cols) cols = r.size();
        }
        return cols;
    }
    [[nodiscard]] const TabularCell& at(std::size_t r, std::size_t c) const noexcept {
        static const TabularCell kBlank{};
        if (r >= rows.size() || c >= rows[r].size()) return kBlank;
        return rows[r][c];
    }
};

struct TabularImportOptions {
    TabularImportMode mode{TabularImportMode::Delimited};
    std::string delimiters{","};              ///< Multi-delimiter set, e.g. ",;\t ".
    bool treat_consecutive_delimiters_as_one{false};
    char text_qualifier{'"'};                 ///< '"' or '\'' or '\0' (none).
    char decimal_separator{'.'};              ///< '.' or ','.
    char thousands_separator{'\0'};           ///< '\0', ',', '.', or ' '.
    DateOrder date_order{DateOrder::MDY};
    std::size_t skip_rows{0};                 ///< Number of leading physical lines to skip.
    bool has_header_row{false};               ///< Promote first parsed row to `headers`.
    bool skip_blank_lines{true};
    bool parse_dates{true};
    bool strip_utf8_bom{true};
    std::string comment_prefixes{};           ///< e.g. "#;" to skip comment lines.
    std::vector<std::size_t> fixed_widths{};  ///< Column widths for FixedWidth mode.
};

struct TabularExportOptions {
    char delimiter{','};
    char text_qualifier{'"'};
    char decimal_separator{'.'};
    bool write_headers{true};
    bool quote_all_text{false};
    std::string datetime_format{"yyyy-MM-dd HH:mm:ss"};
};

// --- Locale & cell coercion helpers -----------------------------------------

/// Parse a date/time string honoring `order` (all 6 D/M/Y permutations) as well
/// as ISO-8601. Returns serial days since 1899-12-30, or nullopt if not a date.
[[nodiscard]] std::optional<double> parse_locale_datetime(std::string_view text,
                                                          DateOrder order) noexcept;

/// Parse a locale-formatted number honoring decimal/thousands separators and
/// Fortran d/D exponents.
[[nodiscard]] std::optional<double> parse_locale_number(std::string_view text,
                                                        char decimal_sep = '.',
                                                        char thousands_sep = '\0') noexcept;

/// Coerce a single raw field token into Blank / Number / DateTime / Text.
/// If `was_quoted` is true, numeric/date coercion is bypassed (Ch. 3 qualifier rule).
[[nodiscard]] TabularCell coerce_tabular_cell(std::string_view raw,
                                              bool was_quoted,
                                              const TabularImportOptions& opts);

// --- Delimited & Fixed-Width text codecs ------------------------------------

[[nodiscard]] gs::core::Result<TabularTable> parse_delimited_text(
    std::string_view text, const TabularImportOptions& opts = {});

[[nodiscard]] gs::core::Result<TabularTable> parse_fixed_width_text(
    std::string_view text, const TabularImportOptions& opts);

[[nodiscard]] gs::core::Result<std::string> write_delimited_text(
    const TabularTable& table, const TabularExportOptions& opts = {});

// --- SYLK (.slk) codec ------------------------------------------------------

[[nodiscard]] gs::core::Result<TabularTable> parse_sylk(
    std::string_view text, const TabularImportOptions& opts = {});

[[nodiscard]] gs::core::Result<std::string> write_sylk(const TabularTable& table);

// --- dBASE III/IV (.dbf) binary codec ---------------------------------------

[[nodiscard]] gs::core::Result<TabularTable> parse_dbf(std::span<const uint8_t> bytes);

[[nodiscard]] gs::core::Result<std::vector<uint8_t>> write_dbf(const TabularTable& table);

// --- Clipboard & Legacy Excel (OLE2 CFBF / BIFF5 / BIFF8, SYLK, TSV) codec --

/// Metadata for a sheet stored inside a BIFF5/BIFF8 .xls workbook.
struct BiffSheetInfo {
    std::string name;
    uint32_t index{0};
    uint32_t bof_offset{0};
    bool hidden{false};
};

/// Extract the "Workbook" or "Book" stream from an OLE2 Compound Binary File
/// (CFBF, magic D0 CF 11 E0 A1 B1 1A E1). Supports FAT, DIFAT, and MiniFAT.
[[nodiscard]] gs::core::Result<std::vector<uint8_t>> extract_ole2_workbook_stream(
    std::span<const uint8_t> bytes);

/// List worksheets inside a BIFF5/BIFF8 stream or OLE2 .xls container.
[[nodiscard]] gs::core::Result<std::vector<BiffSheetInfo>> biff_list_sheets(
    std::span<const uint8_t> bytes);

/// Parse a specific sheet (0-based index, or first sheet when nullopt) from a
/// BIFF5/BIFF8 stream or OLE2 .xls container.
[[nodiscard]] gs::core::Result<TabularTable> parse_biff_sheet(
    std::span<const uint8_t> bytes,
    std::optional<uint32_t> sheet_index = std::nullopt,
    bool detect_dates = false);

[[nodiscard]] gs::core::Result<TabularTable> parse_biff(std::span<const uint8_t> bytes);

/// Encode a TabularTable into a valid BIFF8 binary stream (BOF, NUMBER, LABEL, EOF).
[[nodiscard]] gs::core::Result<std::vector<uint8_t>> write_biff8(const TabularTable& table);

/// Auto-detect and parse clipboard payloads: BIFF5/BIFF8 binary, SYLK text, or TSV/CSV text.
[[nodiscard]] gs::core::Result<TabularTable> parse_clipboard_data(
    std::span<const uint8_t> bytes, const TabularImportOptions& opts = {});

// --- File-level auto-detect read / write ------------------------------------

[[nodiscard]] TabularFormat detect_tabular_format(const std::filesystem::path& path) noexcept;

[[nodiscard]] gs::core::Result<TabularTable> read_tabular_file(
    const std::filesystem::path& path, const TabularImportOptions& opts = {});

[[nodiscard]] gs::core::Result<void> write_tabular_file(
    const std::filesystem::path& path,
    const TabularTable& table,
    const TabularExportOptions& opts = {});

}  // namespace gs::io
