#pragma once
// =============================================================================
//  gs_io/excel_codec.hpp — Non-destructive Excel (.XLSX / .XLS / .XLSM) codec
//  (Task T-030, WS-03, Spec Ch. 3, Milestone M2)
//
//  Capabilities
//  ------------
//  * Read   : .XLSX / .XLSM (OpenXML SpreadsheetML via libzip: workbook.xml,
//             workbook.xml.rels, sharedStrings.xml, styles.xml, sheetN.xml) and
//             legacy .XLS (BIFF5/BIFF8 through tabular_text::parse_biff()).
//             Cell types: shared string, inline string, formula string result,
//             number, boolean, error, ISO date, blank.  Date-formatted numeric
//             cells (built-in numFmtIds 14..22, 27..36, 45..47, 50..58 or a
//             custom format code with y/m/d/h/s tokens) are returned as
//             TabularCell::DateTime serial days (1899-12-30 epoch).
//  * Write  : excel_write_new() / excel_write_workbook() emit minimal, valid
//             OpenXML packages (inline strings, one date style).
//  * Edit   : excel_apply_edits() / excel_set_cells() are NON-DESTRUCTIVE.
//             Only the targeted worksheet part (e.g. xl/worksheets/sheet1.xml)
//             is regenerated; every other archive entry — other sheets,
//             styles.xml, sharedStrings.xml, theme, drawings, charts,
//             xl/vbaProject.bin (XLSM), customXml, docProps — is left
//             byte-for-byte untouched by libzip's in-place archive rewrite.
//             Inside the edited sheet only the touched <c> elements are
//             replaced; untouched cells keep their original XML verbatim and
//             edited cells keep their `s=` style index, so number formats,
//             fonts, fills, borders and conditional formatting are preserved.
//             XML outside <sheetData> (cols, mergeCells, dataValidations,
//             conditionalFormatting, pageSetup, ...) is carried over verbatim.
//             Legacy .XLS editing is not supported (returns UnsupportedFormat)
//             because BIFF rewriting would discard styles/sheets.
// =============================================================================

#include "tabular_text.hpp"

#include <gs/core/job.hpp>
#include <gs/core/types.hpp>

#include <cstdint>
#include <filesystem>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <cstddef>

namespace gs::io {

enum class ExcelFormat : uint8_t {
    Xlsx = 0,
    Xlsm,
    Xls,
    Ods,
};

[[nodiscard]] ExcelFormat excel_format_from_path(const std::filesystem::path& path);
[[nodiscard]] std::string_view excel_format_name(ExcelFormat fmt) noexcept;

/// Worksheet metadata discovered from xl/workbook.xml + its relationships.
struct ExcelSheetInfo {
    std::string name;
    uint32_t index{0};       ///< 0-based workbook order
    std::string rel_id;      ///< e.g. "rId1"
    std::string part_path;   ///< e.g. "xl/worksheets/sheet1.xml"
    bool hidden{false};
};

struct ExcelImportOptions {
    std::string sheet;            ///< Sheet name; when empty `sheet_index` is used.
    uint32_t sheet_index{0};
    bool first_row_headers{false};
    bool detect_dates{true};
    std::size_t max_rows{0};      ///< 0 = all rows.
};

/// A1-style cell reference helpers (row and col are 0-based).
[[nodiscard]] std::string excel_cell_ref_name(uint32_t row, uint32_t col);
[[nodiscard]] gs::core::Result<std::pair<uint32_t, uint32_t>> excel_parse_cell_ref(std::string_view a1);

/// Digest of one archive member, used to prove non-destructive edits.
struct ExcelArchiveEntry {
    std::string name;
    uint64_t size{0};
    uint32_t crc32{0};
    bool operator==(const ExcelArchiveEntry&) const = default;
};

// --- Reading -----------------------------------------------------------------

[[nodiscard]] gs::core::Result<std::vector<ExcelSheetInfo>> excel_list_sheets(
    const std::filesystem::path& path, gs::core::JobContext* job = nullptr);

[[nodiscard]] gs::core::Result<TabularTable> excel_read_sheet(
    const std::filesystem::path& path,
    const ExcelImportOptions& opts = {},
    gs::core::JobContext* job = nullptr);

/// Convenience alias of excel_read_sheet() with default options.
[[nodiscard]] gs::core::Result<TabularTable> excel_read_file(
    const std::filesystem::path& path,
    const ExcelImportOptions& opts = {},
    gs::core::JobContext* job = nullptr);

/// List every archive member (name, uncompressed size, CRC-32) in archive order.
[[nodiscard]] gs::core::Result<std::vector<ExcelArchiveEntry>> excel_archive_entries(
    const std::filesystem::path& path);

/// Read a single archive member verbatim (e.g. "xl/styles.xml", "xl/worksheets/sheet2.xml").
[[nodiscard]] gs::core::Result<std::string> excel_read_part(
    const std::filesystem::path& path, std::string_view member_name);

// --- Non-destructive editing --------------------------------------------------

struct ExcelCellEdit {
    uint32_t row{0};
    uint32_t col{0};
    TabularCell cell{};   ///< Blank clears the cell.
};

struct ExcelSheetEdit {
    std::string sheet;                  ///< Target sheet name (must exist).
    std::vector<ExcelCellEdit> cells;
};

/// Apply cell edits to `path` in place. Only the targeted worksheet parts are
/// rewritten; all other archive entries stay byte-for-byte identical.
/// Edits to a sheet that does not exist fail with InvalidArgument and leave the
/// file untouched (all edits are validated before the archive is opened for
/// writing).
[[nodiscard]] gs::core::Result<void> excel_apply_edits(
    const std::filesystem::path& path,
    const std::vector<ExcelSheetEdit>& edits,
    gs::core::JobContext* job = nullptr);

/// Single-sheet convenience wrapper around excel_apply_edits().
[[nodiscard]] gs::core::Result<void> excel_set_cells(
    const std::filesystem::path& path,
    std::string_view sheet,
    const std::vector<ExcelCellEdit>& cells,
    gs::core::JobContext* job = nullptr);

// --- Writing ------------------------------------------------------------------

struct ExcelNamedTable {
    std::string name;
    TabularTable table;
};

struct ExcelWriteOptions {
    std::string sheet_name{"Sheet1"};            ///< Used by excel_write_new().
    ExcelFormat format{ExcelFormat::Xlsx};
    bool first_row_headers{false};               ///< When true `table.headers` is written as row 0.
};

/// Create a new single-sheet workbook (overwrites `path`).
[[nodiscard]] gs::core::Result<void> excel_write_new(
    const std::filesystem::path& path,
    const TabularTable& table,
    const ExcelWriteOptions& opts = {},
    gs::core::JobContext* job = nullptr);

/// Create a new multi-sheet workbook (overwrites `path`). Sheet names must be
/// unique, non-empty and <= 31 characters.
[[nodiscard]] gs::core::Result<void> excel_write_workbook(
    const std::filesystem::path& path,
    std::span<const ExcelNamedTable> sheets,
    ExcelFormat format = ExcelFormat::Xlsx,
    bool first_row_headers = false,
    gs::core::JobContext* job = nullptr);

// --- OpenDocument Spreadsheet (.ods) convenience APIs ------------------------

[[nodiscard]] gs::core::Result<TabularTable> read_ods_sheet(
    const std::filesystem::path& path,
    const ExcelImportOptions& opts = {},
    gs::core::JobContext* job = nullptr);

[[nodiscard]] gs::core::Result<void> write_ods_sheet(
    const std::filesystem::path& path,
    const TabularTable& table,
    const ExcelWriteOptions& opts = {},
    gs::core::JobContext* job = nullptr);

[[nodiscard]] gs::core::Result<void> write_ods_workbook(
    const std::filesystem::path& path,
    std::span<const ExcelNamedTable> sheets,
    bool first_row_headers = false,
    gs::core::JobContext* job = nullptr);

}  // namespace gs::io
