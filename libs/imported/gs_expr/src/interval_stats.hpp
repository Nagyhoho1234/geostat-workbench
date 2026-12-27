#pragma once
// =============================================================================
//  gs_expr/interval_stats.hpp — Worksheet interval statistics & transform
//  evaluator (Task T-011, Spec Appendix A & Ch. 3 "Transform").
//
//  Supports forward and reverse column ranges (A..Z, Z..A, AA..AZ) and row
//  ranges (_1.._100, _100.._1) with Surfer/Appendix A NoData & blank skipping:
//    sum, avg/mean, std/stdev, stdp/stdevp, var, varp,
//    min/rowmin/colmin, max/rowmax/colmax, count, median,
//    first, last, range, sumsq, rms, prod.
// =============================================================================

#include "ast.hpp"
#include "builtins.hpp"

#include <gs/core/types.hpp>

#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>
#include <cstddef>

namespace gs::expr {

// --- Spreadsheet column / row reference helpers ------------------------------

// Convert 1-based Excel/Surfer column label ("A"->0, "Z"->25, "AA"->26) to
// 0-based column index. Returns nullopt on invalid label or overflow.
[[nodiscard]] std::optional<uint64_t> parse_column_label(std::string_view label) noexcept;

// Convert 0-based column index to uppercase label (0->"A", 25->"Z", 26->"AA").
[[nodiscard]] std::string format_column_label(uint64_t col_index);

// Parse a 1-based row reference "_1" -> 0, "_100" -> 99. Returns nullopt if invalid.
[[nodiscard]] std::optional<uint64_t> parse_row_ref(std::string_view ref) noexcept;

// Parse an explicit cell reference "A1" -> (row=0, col=0), "AA10" -> (9, 26).
struct CellCoord {
    uint64_t row{0};
    uint64_t col{0};
};
[[nodiscard]] std::optional<CellCoord> parse_cell_ref(std::string_view ref) noexcept;

// --- Interval statistic aggregation over a sequence of ExprValues ------------

enum class IntervalStatKind : uint8_t {
    Sum = 0,
    Avg,
    Std,      // sample std dev (N - 1)
    StdP,     // population std dev (N)
    Var,      // sample variance (N - 1)
    VarP,     // population variance (N)
    Min,
    Max,
    Count,
    Median,
    First,
    Last,
    Range,    // max - min
    SumSq,
    Rms,
    Prod
};

// Map canonical lowercase function name ("sum", "avg", "std", "rowmin",
// "rowmax", "colmin", "colmax", "median", "first", "last", ...) to enum.
[[nodiscard]] std::optional<IntervalStatKind> parse_interval_stat_name(
    std::string_view canonical_name) noexcept;

// Compute an interval statistic over an ordered sequence of cell values.
// Blank / NoData / non-numeric string cells are skipped (not treated as zero).
// `Count` returns 0.0 when no valid numeric cells exist; all other stats return
// `kNoDataValue` (and `Std`/`Var` require >= 2 valid numeric values).
[[nodiscard]] double compute_interval_stat(IntervalStatKind kind,
                                           std::span<const ExprValue> values) noexcept;

// --- Abstract Worksheet Read View --------------------------------------------
// Decouples gs_expr from gs_worksheet (T-065): any dense or sparse table can
// implement `cell(row, col)` returning ExprValue(kNoDataValue) for blank cells.
class IWorksheetView {
public:
    virtual ~IWorksheetView() = default;
    [[nodiscard]] virtual uint64_t row_count() const noexcept = 0;
    [[nodiscard]] virtual uint64_t col_count() const noexcept = 0;
    // 0-based (row, col). Blank cells MUST return ExprValue(gs::core::kNoDataValue).
    [[nodiscard]] virtual ExprValue cell(uint64_t row, uint64_t col) const = 0;
};

// Simple in-memory dense worksheet view convenient for tests and small tables.
struct DenseWorksheetView final : public IWorksheetView {
    uint64_t rows{0};
    uint64_t cols{0};
    std::vector<ExprValue> cells;  // row-major rows * cols

    [[nodiscard]] uint64_t row_count() const noexcept override { return rows; }
    [[nodiscard]] uint64_t col_count() const noexcept override { return cols; }
    [[nodiscard]] ExprValue cell(uint64_t r, uint64_t c) const override {
        if (r >= rows || c >= cols) return ExprValue(core::kNoDataValue);
        const std::size_t idx = static_cast<std::size_t>(r * cols + c);
        return idx < cells.size() ? cells[idx] : ExprValue(core::kNoDataValue);
    }
};

// Evaluate a Worksheet Transform expression (supporting A..Z, Z..A, _1.._5,
// _5.._1, column refs A, row refs _1, cell refs A1, and all Appendix A scalar
// functions/operators) at target position (current_row, current_col) (0-based).
[[nodiscard]] core::Result<ExprValue> eval_worksheet_ast(
    const ExprNode& root,
    const IWorksheetView& sheet,
    uint64_t current_row,
    uint64_t current_col,
    const EvalOptions& opts = {});

[[nodiscard]] core::Result<ExprValue> eval_worksheet_expr(
    std::string_view expression,
    const IWorksheetView& sheet,
    uint64_t current_row,
    uint64_t current_col,
    const EvalOptions& opts = {});

}  // namespace gs::expr
