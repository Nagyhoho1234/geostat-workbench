// =============================================================================
//  gs_expr/interval_stats.cpp — Worksheet interval statistics & transform
//  evaluator (Task T-011, App. A & Ch. 3).
// =============================================================================

#include "interval_stats.hpp"
#include "expr_safe_cast.hpp"
#include "parser.hpp"
#include "vm.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <limits>
#include <numbers>
#include <string>
#include <vector>
#include <cstddef>
#include <optional>
#include <span>
#include <string_view>
#include <utility>

namespace gs::expr {

using core::ErrorCode;
using core::Result;
using core::kNoDataValue;

namespace {

constexpr double kPi = std::numbers::pi_v<double>;
constexpr double kE = std::numbers::e_v<double>;

[[nodiscard]] bool is_valid_numeric(const ExprValue& v) noexcept {
    if (!v.is_number()) return false;
    const double d = v.as_number();
    return !core::is_nodata(d) && std::isfinite(d);
}

// Expand a RangeExpr (e.g. A..E, E..A, _1.._5, _5.._1) into ordered values.
// Traversal order follows the written direction (so Z..A scans Z down to A).
[[nodiscard]] Result<std::vector<ExprValue>> collect_range_values(
    const RangeExpr& rng,
    const IWorksheetView& sheet,
    uint64_t current_row,
    uint64_t current_col) {
    if (!rng.first || !rng.last ||
        !rng.first->is<VariableRef>() || !rng.last->is<VariableRef>()) {
        return core::make_error(ErrorCode::InvalidArgument,
                                "interval range endpoints must be column or row references");
    }
    const std::string& a = rng.first->as<VariableRef>().name;
    const std::string& b = rng.last->as<VariableRef>().name;

    // 1. Column range: A..Z or Z..A (evaluated along current_row)
    if (auto ca = parse_column_label(a), cb = parse_column_label(b);
        ca.has_value() && cb.has_value()) {
        const uint64_t lo = std::min(*ca, *cb);
        const uint64_t hi = std::max(*ca, *cb);
        const uint64_t span = hi - lo + 1;
        if (span > 1'000'000ULL) {
            return core::make_error(ErrorCode::InvalidArgument,
                                    "column interval range exceeds 1,000,000 cells");
        }
        std::vector<ExprValue> vals;
        vals.reserve(static_cast<std::size_t>(span));
        if (*ca <= *cb) {
            for (uint64_t c = *ca; c <= *cb; ++c) {
                vals.push_back(sheet.cell(current_row, c));
            }
        } else {
            for (uint64_t k = 0; k < span; ++k) {
                vals.push_back(sheet.cell(current_row, *ca - k));
            }
        }
        return vals;
    }

    // 2. Row range: _1.._10 or _10.._1 (evaluated along current_col)
    if (auto ra = parse_row_ref(a), rb = parse_row_ref(b);
        ra.has_value() && rb.has_value()) {
        const uint64_t lo = std::min(*ra, *rb);
        const uint64_t hi = std::max(*ra, *rb);
        const uint64_t span = hi - lo + 1;
        if (span > 10'000'000ULL) {
            return core::make_error(ErrorCode::InvalidArgument,
                                    "row interval range exceeds 10,000,000 cells");
        }
        std::vector<ExprValue> vals;
        vals.reserve(static_cast<std::size_t>(span));
        if (*ra <= *rb) {
            for (uint64_t r = *ra; r <= *rb; ++r) {
                vals.push_back(sheet.cell(r, current_col));
            }
        } else {
            for (uint64_t k = 0; k < span; ++k) {
                vals.push_back(sheet.cell(*ra - k, current_col));
            }
        }
        return vals;
    }

    // 3. Explicit 2D cell range: A1..C3 (row-major in specified direction)
    if (auto p1 = parse_cell_ref(a), p2 = parse_cell_ref(b);
        p1.has_value() && p2.has_value()) {
        const uint64_t r_span = (p1->row <= p2->row) ? (p2->row - p1->row + 1) : (p1->row - p2->row + 1);
        const uint64_t c_span = (p1->col <= p2->col) ? (p2->col - p1->col + 1) : (p1->col - p2->col + 1);
        if (r_span > 1'000'000ULL || c_span > 1'000'000ULL || r_span * c_span > 10'000'000ULL) {
            return core::make_error(ErrorCode::InvalidArgument, "cell range too large");
        }
        std::vector<ExprValue> vals;
        vals.reserve(static_cast<std::size_t>(r_span * c_span));
        for (uint64_t ri = 0; ri < r_span; ++ri) {
            const uint64_t r = (p1->row <= p2->row) ? (p1->row + ri) : (p1->row - ri);
            for (uint64_t ci = 0; ci < c_span; ++ci) {
                const uint64_t c = (p1->col <= p2->col) ? (p1->col + ci) : (p1->col - ci);
                vals.push_back(sheet.cell(r, c));
            }
        }
        return vals;
    }

    return core::make_error(ErrorCode::InvalidArgument,
                            "mismatched or invalid interval range endpoints: " + a + ".." + b);
}

// Recursive AST evaluator for worksheet expressions (supports RangeExpr inside
// interval stat calls while delegating all scalar builtins & operators consistently).
class WorksheetEvaluator {
public:
    WorksheetEvaluator(const IWorksheetView& sheet,
                       uint64_t row,
                       uint64_t col,
                       const EvalOptions& opts)
        : sheet_(sheet), row_(row), col_(col), opts_(opts), rng_(opts.rng_seed) {}

    [[nodiscard]] Result<ExprValue> eval(const ExprNode& node) {
        switch (node.kind()) {
            case NodeKind::Number:
                return ExprValue(node.as<NumberLit>().value);
            case NodeKind::String:
                return ExprValue(node.as<StringLit>().value);
            case NodeKind::Variable:
                return resolve_var(node.as<VariableRef>().name);
            case NodeKind::Unary: {
                const auto& u = node.as<UnaryExpr>();
                auto v = eval(*u.operand);
                if (!v) return v.error();
                return eval_unary_val(u.op, *v);
            }
            case NodeKind::Binary:
                return eval_binary_chain(node);
            case NodeKind::Ternary: {
                const auto& t = node.as<TernaryExpr>();
                auto c = eval(*t.condition);
                if (!c) return c.error();
                return c->is_truthy() ? eval(*t.when_true) : eval(*t.when_false);
            }
            case NodeKind::If: {
                const auto& f = node.as<IfExpr>();
                auto c = eval(*f.condition);
                if (!c) return c.error();
                return c->is_truthy() ? eval(*f.when_true) : eval(*f.when_false);
            }
            case NodeKind::Call:
                return eval_call(node.as<CallExpr>());
            case NodeKind::Range:
                return core::make_error(ErrorCode::InvalidArgument,
                                        "range expression must be passed to an interval statistic function");
        }
        return core::make_error(ErrorCode::InvalidArgument, "unknown AST node kind");
    }

private:
    const IWorksheetView& sheet_;
    uint64_t row_;
    uint64_t col_;
    EvalOptions opts_;
    uint64_t rng_;

    [[nodiscard]] Result<ExprValue> resolve_var(const std::string& name) const {
        // Explicit cell reference (e.g. A1, AA12)
        if (auto cc = parse_cell_ref(name); cc.has_value()) {
            return sheet_.cell(cc->row, cc->col);
        }
        // Row reference (_1, _2, ...) at current column
        if (auto rr = parse_row_ref(name); rr.has_value()) {
            return sheet_.cell(*rr, col_);
        }
        // Reserved non-column constants
        if (name == "TRUE") return ExprValue(1.0);
        if (name == "FALSE") return ExprValue(0.0);
        if (name == "NODATA") return ExprValue(kNoDataValue);
        if (name == "ROW") return ExprValue(static_cast<double>(row_ + 1));
        if (name == "COL") return ExprValue(static_cast<double>(col_ + 1));
        // Column letter (A, B, ..., Z, AA, ...) at current row.
        // Note: "PI" could be column PI (col 424) or constant PI; treat PI as constant
        // if beyond sheet width, otherwise as column!
        if (name == "PI") {
            const auto pi_col = parse_column_label("PI").value();
            if (pi_col < sheet_.col_count()) return sheet_.cell(row_, pi_col);
            return ExprValue(kPi);
        }
        if (auto cc = parse_column_label(name); cc.has_value()) {
            return sheet_.cell(row_, *cc);
        }
        if (name == "E") return ExprValue(kE);
        return core::make_error(ErrorCode::InvalidArgument,
                                "unknown worksheet reference '" + name + "'");
    }

    // Evaluates a binary node together with the left-associative chain hanging
    // off its left operand (a+b+c+... is a left-deep tree) in a loop, so the
    // native recursion depth does not grow with the chain length.
    [[nodiscard]] Result<ExprValue> eval_binary_chain(const ExprNode& top) {
        const std::vector<const BinaryExpr*> spine = binary_left_spine(top);
        auto acc = eval(*spine.back()->lhs);
        if (!acc) return acc.error();
        for (auto it = spine.rbegin(); it != spine.rend(); ++it) {
            const BinaryExpr& b = **it;
            if (b.op == BinaryOp::LogicalAnd) {
                if (!acc->is_truthy()) {
                    acc = ExprValue(0.0);
                    continue;
                }
                auto r = eval(*b.rhs);
                if (!r) return r.error();
                acc = ExprValue(r->is_truthy() ? 1.0 : 0.0);
                continue;
            }
            if (b.op == BinaryOp::LogicalOr) {
                if (acc->is_truthy()) {
                    acc = ExprValue(1.0);
                    continue;
                }
                auto r = eval(*b.rhs);
                if (!r) return r.error();
                acc = ExprValue(r->is_truthy() ? 1.0 : 0.0);
                continue;
            }
            auto r = eval(*b.rhs);
            if (!r) return r.error();
            acc = eval_binary_val(b.op, *acc, *r);
            if (!acc) return acc.error();
        }
        return acc;
    }

    [[nodiscard]] Result<ExprValue> eval_call(const CallExpr& c) {
        // Check if this is an interval stat call (or min/max with a RangeExpr arg).
        const auto stat_kind = parse_interval_stat_name(c.callee);
        bool has_range_arg = false;
        for (const auto& a : c.args) {
            if (a->is<RangeExpr>()) {
                has_range_arg = true;
                break;
            }
        }

        if (stat_kind.has_value() &&
            (has_range_arg || (c.callee != "min" && c.callee != "max"))) {
            if (c.args.empty()) {
                return core::make_error(ErrorCode::InvalidArgument,
                                        "interval statistic '" + c.callee + "' requires at least one argument");
            }
            std::vector<ExprValue> collected;
            for (const auto& arg : c.args) {
                if (arg->is<RangeExpr>()) {
                    auto rv = collect_range_values(arg->as<RangeExpr>(), sheet_, row_, col_);
                    if (!rv) return rv.error();
                    collected.insert(collected.end(), rv->begin(), rv->end());
                } else {
                    auto sv = eval(*arg);
                    if (!sv) return sv.error();
                    collected.push_back(std::move(*sv));
                }
            }
            return ExprValue(compute_interval_stat(*stat_kind, collected));
        }

        if (has_range_arg) {
            return core::make_error(ErrorCode::InvalidArgument,
                                    "range argument not supported by function '" + c.callee + "'");
        }

        std::vector<ExprValue> arg_vals;
        arg_vals.reserve(c.args.size());
        for (const auto& arg : c.args) {
            auto v = eval(*arg);
            if (!v) return v.error();
            arg_vals.push_back(std::move(*v));
        }
        return invoke_builtin_by_name(c.callee, arg_vals, opts_, rng_);
    }

    [[nodiscard]] Result<ExprValue> eval_unary_val(UnaryOp op, const ExprValue& v) const {
        if (!v.is_number()) {
            if (op == UnaryOp::LogicalNot) return ExprValue(v.is_truthy() ? 0.0 : 1.0);
            return core::make_error(ErrorCode::InvalidArgument, "unary numeric op on string");
        }
        const double x = v.as_number();
        if (core::is_nodata(x)) {
            return ExprValue(op == UnaryOp::LogicalNot ? 1.0 : kNoDataValue);
        }
        switch (op) {
            case UnaryOp::Plus:       return ExprValue(x);
            case UnaryOp::Negate:     return ExprValue(-x);
            case UnaryOp::LogicalNot: return ExprValue(x == 0.0 ? 1.0 : 0.0);
            case UnaryOp::BitwiseNot: return ExprValue(static_cast<double>(~detail::safe_to_i64(x)));
        }
        return core::make_error(ErrorCode::InvalidArgument, "unknown unary op");
    }

    [[nodiscard]] Result<ExprValue> eval_binary_val(BinaryOp op, const ExprValue& lhs,
                                                    const ExprValue& rhs) const {
        if (lhs.is_string() || rhs.is_string()) {
            if (op == BinaryOp::Add && lhs.is_string() && rhs.is_string()) {
                return ExprValue(lhs.as_string() + rhs.as_string());
            }
            if (lhs.is_string() && rhs.is_string()) {
                const int cmp = lhs.as_string().compare(rhs.as_string());
                switch (op) {
                    case BinaryOp::Equal:        return ExprValue(cmp == 0 ? 1.0 : 0.0);
                    case BinaryOp::NotEqual:     return ExprValue(cmp != 0 ? 1.0 : 0.0);
                    case BinaryOp::Less:         return ExprValue(cmp < 0 ? 1.0 : 0.0);
                    case BinaryOp::LessEqual:    return ExprValue(cmp <= 0 ? 1.0 : 0.0);
                    case BinaryOp::Greater:      return ExprValue(cmp > 0 ? 1.0 : 0.0);
                    case BinaryOp::GreaterEqual: return ExprValue(cmp >= 0 ? 1.0 : 0.0);
                    default: break;
                }
            }
            return core::make_error(ErrorCode::InvalidArgument, "unsupported string binary op");
        }
        const double a = lhs.as_number();
        const double b = rhs.as_number();
        if (op == BinaryOp::Equal)    return ExprValue(a == b ? 1.0 : 0.0);
        if (op == BinaryOp::NotEqual) return ExprValue(a != b ? 1.0 : 0.0);
        if (core::is_nodata(a) || core::is_nodata(b)) return ExprValue(kNoDataValue);

        auto fin = [&](double res) -> Result<ExprValue> {
            if (std::isnan(res) || std::isinf(res)) {
                return opts_.nodata_on_domain_error
                           ? Result<ExprValue>(ExprValue(kNoDataValue))
                           : core::make_error(ErrorCode::InvalidArgument, "numeric domain error");
            }
            return ExprValue(res);
        };

        switch (op) {
            case BinaryOp::Add:          return fin(a + b);
            case BinaryOp::Subtract:     return fin(a - b);
            case BinaryOp::Multiply:     return fin(a * b);
            case BinaryOp::Divide:
                if (b == 0.0) {
                    return opts_.nodata_on_domain_error
                               ? Result<ExprValue>(ExprValue(kNoDataValue))
                               : core::make_error(ErrorCode::InvalidArgument, "division by zero");
                }
                return fin(a / b);
            case BinaryOp::Modulo:       return b == 0.0 ? Result<ExprValue>(ExprValue(0.0)) : fin(std::fmod(a, b));
            case BinaryOp::Power:        return fin(std::pow(a, b));
            case BinaryOp::Less:         return ExprValue(a < b ? 1.0 : 0.0);
            case BinaryOp::LessEqual:    return ExprValue(a <= b ? 1.0 : 0.0);
            case BinaryOp::Greater:      return ExprValue(a > b ? 1.0 : 0.0);
            case BinaryOp::GreaterEqual: return ExprValue(a >= b ? 1.0 : 0.0);
            case BinaryOp::Xor:          return ExprValue(((a != 0.0) != (b != 0.0)) ? 1.0 : 0.0);
            case BinaryOp::BitwiseAnd:
                return ExprValue(static_cast<double>(detail::safe_to_i64(a) &
                                                     detail::safe_to_i64(b)));
            case BinaryOp::BitwiseOr:
                return ExprValue(static_cast<double>(detail::safe_to_i64(a) |
                                                     detail::safe_to_i64(b)));
            default:
                break;
        }
        return core::make_error(ErrorCode::InvalidArgument, "unsupported binary op");
    }
};

}  // namespace

// =============================================================================
//  Public reference parsers
// =============================================================================

std::optional<uint64_t> parse_column_label(std::string_view label) noexcept {
    if (label.empty() || label.size() > 7) return std::nullopt;
    uint64_t acc = 0;
    for (char ch : label) {
        const unsigned char u = static_cast<unsigned char>(ch);
        if (u >= 'A' && u <= 'Z') {
            acc = acc * 26ULL + static_cast<uint64_t>(u - 'A' + 1);
        } else if (u >= 'a' && u <= 'z') {
            acc = acc * 26ULL + static_cast<uint64_t>(u - 'a' + 1);
        } else {
            return std::nullopt;
        }
    }
    if (acc == 0 || acc > core::kMaxWorksheetCols) return std::nullopt;
    return acc - 1;
}

std::string format_column_label(uint64_t col_index) {
    uint64_t n = col_index + 1;
    std::string out;
    while (n > 0) {
        const uint64_t rem = (n - 1) % 26ULL;
        out.push_back(static_cast<char>('A' + rem));
        n = (n - 1) / 26ULL;
    }
    std::reverse(out.begin(), out.end());
    return out;
}

std::optional<uint64_t> parse_row_ref(std::string_view ref) noexcept {
    if (ref.size() < 2 || ref[0] != '_') return std::nullopt;
    uint64_t val = 0;
    for (std::size_t i = 1; i < ref.size(); ++i) {
        const unsigned char u = static_cast<unsigned char>(ref[i]);
        if (u < '0' || u > '9') return std::nullopt;
        if (val > (core::kMaxWorksheetRows - 9ULL) / 10ULL) return std::nullopt;
        val = val * 10ULL + static_cast<uint64_t>(u - '0');
    }
    if (val == 0 || val > core::kMaxWorksheetRows) return std::nullopt;
    return val - 1;
}

std::optional<CellCoord> parse_cell_ref(std::string_view ref) noexcept {
    std::size_t split = 0;
    while (split < ref.size() && std::isalpha(static_cast<unsigned char>(ref[split]))) {
        ++split;
    }
    if (split == 0 || split == ref.size()) return std::nullopt;
    const auto col = parse_column_label(ref.substr(0, split));
    if (!col.has_value()) return std::nullopt;

    uint64_t row = 0;
    for (std::size_t i = split; i < ref.size(); ++i) {
        const unsigned char u = static_cast<unsigned char>(ref[i]);
        if (u < '0' || u > '9') return std::nullopt;
        if (row > (core::kMaxWorksheetRows - 9ULL) / 10ULL) return std::nullopt;
        row = row * 10ULL + static_cast<uint64_t>(u - '0');
    }
    if (row == 0 || row > core::kMaxWorksheetRows) return std::nullopt;
    return CellCoord{row - 1, *col};
}

// =============================================================================
//  Interval statistics
// =============================================================================

std::optional<IntervalStatKind> parse_interval_stat_name(std::string_view n) noexcept {
    if (n == "sum") return IntervalStatKind::Sum;
    if (n == "avg" || n == "mean") return IntervalStatKind::Avg;
    if (n == "std" || n == "stdev") return IntervalStatKind::Std;
    if (n == "stdp" || n == "stdevp") return IntervalStatKind::StdP;
    if (n == "var") return IntervalStatKind::Var;
    if (n == "varp") return IntervalStatKind::VarP;
    if (n == "min" || n == "rowmin" || n == "colmin") return IntervalStatKind::Min;
    if (n == "max" || n == "rowmax" || n == "colmax") return IntervalStatKind::Max;
    if (n == "count") return IntervalStatKind::Count;
    if (n == "median" || n == "med") return IntervalStatKind::Median;
    if (n == "first") return IntervalStatKind::First;
    if (n == "last") return IntervalStatKind::Last;
    if (n == "range") return IntervalStatKind::Range;
    if (n == "sumsq") return IntervalStatKind::SumSq;
    if (n == "rms") return IntervalStatKind::Rms;
    if (n == "prod") return IntervalStatKind::Prod;
    return std::nullopt;
}

double compute_interval_stat(IntervalStatKind kind,
                             std::span<const ExprValue> values) noexcept {
    // Filter valid numeric cells (skip NoData, NaN, and text/blank cells).
    std::vector<double> valid;
    valid.reserve(values.size());
    for (const ExprValue& v : values) {
        if (is_valid_numeric(v)) valid.push_back(v.as_number());
    }

    if (kind == IntervalStatKind::Count) {
        return static_cast<double>(valid.size());
    }
    if (valid.empty()) return kNoDataValue;

    switch (kind) {
        case IntervalStatKind::First:
            return valid.front();
        case IntervalStatKind::Last:
            return valid.back();
        case IntervalStatKind::Sum: {
            double s = 0.0;
            for (double v : valid) s += v;
            return s;
        }
        case IntervalStatKind::Avg: {
            double s = 0.0;
            for (double v : valid) s += v;
            return s / static_cast<double>(valid.size());
        }
        case IntervalStatKind::Min: {
            double m = valid[0];
            for (double v : valid) if (v < m) m = v;
            return m;
        }
        case IntervalStatKind::Max: {
            double m = valid[0];
            for (double v : valid) if (v > m) m = v;
            return m;
        }
        case IntervalStatKind::Range: {
            double lo = valid[0], hi = valid[0];
            for (double v : valid) {
                if (v < lo) lo = v;
                if (v > hi) hi = v;
            }
            return hi - lo;
        }
        case IntervalStatKind::SumSq: {
            double s = 0.0;
            for (double v : valid) s += v * v;
            return s;
        }
        case IntervalStatKind::Rms: {
            double s = 0.0;
            for (double v : valid) s += v * v;
            return std::sqrt(s / static_cast<double>(valid.size()));
        }
        case IntervalStatKind::Prod: {
            double p = 1.0;
            for (double v : valid) p *= v;
            return p;
        }
        case IntervalStatKind::Median: {
            std::sort(valid.begin(), valid.end());
            const std::size_t n = valid.size();
            return (n & 1u) ? valid[n / 2] : 0.5 * (valid[n / 2 - 1] + valid[n / 2]);
        }
        case IntervalStatKind::Var:
        case IntervalStatKind::Std:
        case IntervalStatKind::VarP:
        case IntervalStatKind::StdP: {
            const bool sample = (kind == IntervalStatKind::Var || kind == IntervalStatKind::Std);
            if (sample && valid.size() < 2) return kNoDataValue;
            // Welford's numerically stable two-pass algorithm
            double mean = 0.0;
            for (double v : valid) mean += v;
            mean /= static_cast<double>(valid.size());
            double m2 = 0.0;
            for (double v : valid) {
                const double d = v - mean;
                m2 += d * d;
            }
            const double denom = sample ? static_cast<double>(valid.size() - 1)
                                        : static_cast<double>(valid.size());
            const double var = m2 / denom;
            return (kind == IntervalStatKind::Std || kind == IntervalStatKind::StdP)
                       ? std::sqrt(var)
                       : var;
        }
        case IntervalStatKind::Count:
            return static_cast<double>(valid.size());
    }
    return kNoDataValue;
}

Result<ExprValue> eval_worksheet_ast(const ExprNode& root,
                                     const IWorksheetView& sheet,
                                     uint64_t current_row,
                                     uint64_t current_col,
                                     const EvalOptions& opts) {
    WorksheetEvaluator ev(sheet, current_row, current_col, opts);
    return ev.eval(root);
}

Result<ExprValue> eval_worksheet_expr(std::string_view expression,
                                      const IWorksheetView& sheet,
                                      uint64_t current_row,
                                      uint64_t current_col,
                                      const EvalOptions& opts) {
    auto ast = parse(expression);
    if (!ast) return ast.error();
    return eval_worksheet_ast(**ast, sheet, current_row, current_col, opts);
}

}  // namespace gs::expr
