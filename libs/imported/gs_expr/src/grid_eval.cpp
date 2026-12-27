// =============================================================================
//  gs_expr/grid_eval.cpp — High-throughput cache-tiled parallel Grid Math
//  evaluator (Task T-011).
// =============================================================================

#include "grid_eval.hpp"
#include "ast.hpp"
#include "builtins.hpp"
#include "expr_safe_cast.hpp"
#include "special_math.hpp"
#include "parser.hpp"

#include <gs/core/scheduler.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <limits>
#include <mutex>
#include <numbers>
#include <string>
#include <vector>
#include <cstddef>
#include <span>
#include <string_view>
#include <unordered_map>
#include <utility>

namespace gs::expr {

using core::ErrorCode;
using core::Grid2D;
using core::GridGeometry;
using core::JobContext;
using core::JobScheduler;
using core::Result;
using core::kNoDataValue;

namespace {

constexpr std::size_t kTileLen = 1024;
constexpr double kPi = std::numbers::pi_v<double>;
constexpr double kE = std::numbers::e_v<double>;
constexpr double kDegToRad = kPi / 180.0;
constexpr double kRadToDeg = 180.0 / kPi;

enum class SlotKind : uint8_t {
    Grid = 0,
    CoordX,
    CoordY,
    ConstScalar,
    Unbound
};

struct BoundSlot {
    SlotKind kind{SlotKind::Unbound};
    const double* grid_z{nullptr};
    double scalar{0.0};
};

// Fast-path numeric bytecode check: straight-line numeric ops with no strings,
// custom functions, or control-flow jumps -> runs at full AVX2 tile speed!
[[nodiscard]] bool is_straightline_numeric(const CompiledExpr& prog) noexcept {
    if (!prog.str_constants.empty() || !prog.custom_functions.empty()) return false;
    if (prog.max_stack_depth > 32) return false;
    for (const Instruction& ins : prog.code) {
        switch (ins.op) {
            case OpCode::PushNum:
            case OpCode::LoadVar:
            case OpCode::Unary:
            case OpCode::Binary:
            case OpCode::ToBool:
            case OpCode::Pop:
                break;
            case OpCode::CallBuiltin: {
                const BuiltinInfo* bi = builtin_by_id(static_cast<uint16_t>(ins.operand));
                if (!bi) return false;
                // Exclude string builtins & PRNG builtins (PRNG handled per-cell cleanly).
                const std::string_view n = bi->name;
                if (n == "len" || n == "left" || n == "right" || n == "mid" ||
                    n == "lower" || n == "lcase" || n == "upper" || n == "ucase" ||
                    n == "trim" || n == "ltrim" || n == "rtrim" || n == "find" ||
                    n == "replace" || n == "concat" || n == "str" || n == "tostr" ||
                    n == "val" || n == "tonum" || n == "chr" || n == "asc" ||
                    n == "strcmp" || n == "stricmp" ||
                    n == "rand" || n == "randu" || n == "randn" || n == "randnorm" ||
                    n == "randbetween") {
                    return false;
                }
                break;
            }
            default:
                return false;  // PushStr, CallCustom, Jumps
        }
    }
    return true;
}

// Pure numeric check (allows jumps like IF / ?: / && / ||, just no strings/custom).
[[nodiscard]] bool is_numeric_program(const CompiledExpr& prog) noexcept {
    if (!prog.str_constants.empty() || !prog.custom_functions.empty()) return false;
    if (prog.max_stack_depth > 64) return false;
    for (const Instruction& ins : prog.code) {
        if (ins.op == OpCode::PushStr || ins.op == OpCode::CallCustom) return false;
        if (ins.op == OpCode::CallBuiltin) {
            const BuiltinInfo* bi = builtin_by_id(static_cast<uint16_t>(ins.operand));
            if (!bi) return false;
            const std::string_view n = bi->name;
            if (n == "len" || n == "left" || n == "right" || n == "mid" ||
                n == "lower" || n == "lcase" || n == "upper" || n == "ucase" ||
                n == "trim" || n == "ltrim" || n == "rtrim" || n == "find" ||
                n == "replace" || n == "concat" || n == "str" || n == "tostr" ||
                n == "val" || n == "tonum" || n == "chr" || n == "asc" ||
                n == "strcmp" || n == "stricmp") {
                return false;
            }
        }
    }
    return true;
}

[[nodiscard]] inline bool tile_has_nodata(const double* a, std::size_t len) noexcept {
    for (std::size_t i = 0; i < len; ++i) {
        if (a[i] == kNoDataValue || std::isnan(a[i])) return true;
    }
    return false;
}

[[nodiscard]] inline double sanitize_out(double v) noexcept {
    return (std::isnan(v) || std::isinf(v)) ? kNoDataValue : v;
}

[[nodiscard]] inline bool is_truthy_num(double v) noexcept {
    return v != kNoDataValue && std::isfinite(v) && v != 0.0;
}

using detail::safe_to_i64;

[[nodiscard]] inline double safe_shift_left(double a, double b) noexcept {
    const int64_t ia = safe_to_i64(a);
    const int64_t s = safe_to_i64(b);
    if (s < 0 || s >= 63) return 0.0;
    return static_cast<double>(
        static_cast<int64_t>(static_cast<uint64_t>(ia) << static_cast<unsigned>(s)));
}

[[nodiscard]] inline double safe_shift_right(double a, double b) noexcept {
    const int64_t ia = safe_to_i64(a);
    const int64_t s = safe_to_i64(b);
    if (s < 0 || s >= 63) return ia < 0 ? -1.0 : 0.0;
    return static_cast<double>(ia >> s);
}

// Fast numeric builtin dispatch over a tile of `len` doubles (or single scalar).
bool apply_builtin_tile(uint16_t id,
                        double* const* args,
                        std::size_t argc,
                        double* dst,
                        std::size_t len) noexcept {
    const BuiltinInfo* bi = builtin_by_id(id);
    if (!bi) return false;
    const std::string_view n = bi->name;

    if (argc == 0) {
        double c = 0.0;
        if (n == "pi") c = kPi;
        else if (n == "e") c = kE;
        else if (n == "nodata") c = kNoDataValue;
        else return false;
        for (std::size_t i = 0; i < len; ++i) dst[i] = c;
        return true;
    }

    if (n == "isnodata" || n == "isnan") {
        const double* a = args[0];
        for (std::size_t i = 0; i < len; ++i) {
            dst[i] = (a[i] == kNoDataValue || std::isnan(a[i])) ? 1.0 : 0.0;
        }
        return true;
    }

    if (argc == 1) {
        const double* a = args[0];
        const bool any_nd = tile_has_nodata(a, len);
        auto run1 = [&](auto&& fn) {
            if (!any_nd) {
                for (std::size_t i = 0; i < len; ++i) dst[i] = sanitize_out(fn(a[i]));
            } else {
                for (std::size_t i = 0; i < len; ++i) {
                    const double x = a[i];
                    dst[i] = (x == kNoDataValue || std::isnan(x)) ? kNoDataValue : sanitize_out(fn(x));
                }
            }
        };

        if (n == "sin")   { run1([](double x) { return std::sin(x); }); return true; }
        if (n == "cos")   { run1([](double x) { return std::cos(x); }); return true; }
        if (n == "tan")   { run1([](double x) { return std::tan(x); }); return true; }
        if (n == "asin")  { run1([](double x) { return std::asin(x); }); return true; }
        if (n == "acos")  { run1([](double x) { return std::acos(x); }); return true; }
        if (n == "atan")  { run1([](double x) { return std::atan(x); }); return true; }
        if (n == "sinh")  { run1([](double x) { return std::sinh(x); }); return true; }
        if (n == "cosh")  { run1([](double x) { return std::cosh(x); }); return true; }
        if (n == "tanh")  { run1([](double x) { return std::tanh(x); }); return true; }
        if (n == "exp")   { run1([](double x) { return std::exp(x); }); return true; }
        if (n == "exp2")  { run1([](double x) { return std::exp2(x); }); return true; }
        if (n == "ln" || n == "log") {
            run1([](double x) { return x > 0.0 ? std::log(x) : kNoDataValue; });
            return true;
        }
        if (n == "log10") {
            run1([](double x) { return x > 0.0 ? std::log10(x) : kNoDataValue; });
            return true;
        }
        if (n == "log2") {
            run1([](double x) { return x > 0.0 ? std::log2(x) : kNoDataValue; });
            return true;
        }
        if (n == "sqrt") {
            run1([](double x) { return x >= 0.0 ? std::sqrt(x) : kNoDataValue; });
            return true;
        }
        if (n == "cbrt")  { run1([](double x) { return std::cbrt(x); }); return true; }
        if (n == "abs" || n == "fabs") { run1([](double x) { return std::fabs(x); }); return true; }
        if (n == "floor") { run1([](double x) { return std::floor(x); }); return true; }
        if (n == "ceil")  { run1([](double x) { return std::ceil(x); }); return true; }
        if (n == "round") { run1([](double x) { return std::round(x); }); return true; }
        if (n == "trunc" || n == "int") { run1([](double x) { return std::trunc(x); }); return true; }
        if (n == "frac")  { run1([](double x) { return x - std::trunc(x); }); return true; }
        if (n == "sign" || n == "sgn") {
            run1([](double x) { return x > 0.0 ? 1.0 : (x < 0.0 ? -1.0 : 0.0); });
            return true;
        }
        if (n == "d2r" || n == "rad" || n == "radians") {
            run1([](double x) { return x * kDegToRad; });
            return true;
        }
        if (n == "r2d" || n == "deg" || n == "degrees") {
            run1([](double x) { return x * kRadToDeg; });
            return true;
        }
        if (n == "j0") { run1([](double x) { return special::cyl_bessel_j(0.0, x); }); return true; }
        if (n == "j1") { run1([](double x) { return special::cyl_bessel_j(1.0, x); }); return true; }
        if (n == "erf") { run1([](double x) { return std::erf(x); }); return true; }
        return false;
    }

    if (argc == 2) {
        const double* a = args[0];
        const double* b = args[1];
        const bool any_nd = tile_has_nodata(a, len) || tile_has_nodata(b, len);
        auto run2 = [&](auto&& fn) {
            if (!any_nd) {
                for (std::size_t i = 0; i < len; ++i) dst[i] = sanitize_out(fn(a[i], b[i]));
            } else {
                for (std::size_t i = 0; i < len; ++i) {
                    const double x = a[i], y = b[i];
                    dst[i] = (x == kNoDataValue || std::isnan(x) ||
                              y == kNoDataValue || std::isnan(y))
                                 ? kNoDataValue
                                 : sanitize_out(fn(x, y));
                }
            }
        };
        if (n == "pow")   { run2([](double x, double y) { return std::pow(x, y); }); return true; }
        if (n == "atan2") { run2([](double x, double y) { return std::atan2(x, y); }); return true; }
        if (n == "hypot") { run2([](double x, double y) { return std::hypot(x, y); }); return true; }
        if (n == "min")   { run2([](double x, double y) { return std::min(x, y); }); return true; }
        if (n == "max")   { run2([](double x, double y) { return std::max(x, y); }); return true; }
        if (n == "fmod" || n == "mod") {
            run2([](double x, double y) { return y == 0.0 ? 0.0 : std::fmod(x, y); });
            return true;
        }
        return false;
    }

    return false;
}

// Fast tile evaluation for straight-line numeric expressions (zero allocations).
void eval_tile_fast(const CompiledExpr& prog,
                    const std::vector<BoundSlot>& bound_slots,
                    const GridEvalOptions& opts,
                    double y_val,
                    double x0,
                    double dx,
                    std::size_t row_col_offset,
                    std::size_t len,
                    double* out_dst,
                    double (*stack)[kTileLen],
                    uint64_t& rng_state) noexcept {
    std::size_t sp = 0;
    const EvalOptions scalar_opts{opts.nodata_on_domain_error, opts.rng_seed};
    const bool remap_nd = opts.nodata_policy == GridNoDataPolicy::RemapToValue;
    const double remap_val = opts.nodata_remap_value;

    for (const Instruction& ins : prog.code) {
        switch (ins.op) {
            case OpCode::PushNum: {
                const double c = prog.num_constants[ins.operand];
                double* dst = stack[sp++];
                for (std::size_t i = 0; i < len; ++i) dst[i] = c;
                break;
            }
            case OpCode::LoadVar: {
                const BoundSlot& slot = bound_slots[ins.operand];
                double* dst = stack[sp++];
                switch (slot.kind) {
                    case SlotKind::Grid: {
                        const double* src = slot.grid_z + row_col_offset;
                        if (!remap_nd) {
                            for (std::size_t i = 0; i < len; ++i) dst[i] = src[i];
                        } else {
                            for (std::size_t i = 0; i < len; ++i) {
                                const double v = src[i];
                                dst[i] = (v == kNoDataValue || std::isnan(v)) ? remap_val : v;
                            }
                        }
                        break;
                    }
                    case SlotKind::CoordX:
                        for (std::size_t i = 0; i < len; ++i) {
                            dst[i] = x0 + static_cast<double>(i) * dx;
                        }
                        break;
                    case SlotKind::CoordY:
                        for (std::size_t i = 0; i < len; ++i) dst[i] = y_val;
                        break;
                    case SlotKind::ConstScalar:
                    case SlotKind::Unbound:
                        for (std::size_t i = 0; i < len; ++i) dst[i] = slot.scalar;
                        break;
                }
                break;
            }
            case OpCode::Unary: {
                double* a = stack[sp - 1];
                const auto op = static_cast<UnaryOp>(ins.operand);
                if (op == UnaryOp::Negate) {
                    if (!tile_has_nodata(a, len)) {
                        for (std::size_t i = 0; i < len; ++i) a[i] = -a[i];
                    } else {
                        for (std::size_t i = 0; i < len; ++i) {
                            if (!(a[i] == kNoDataValue || std::isnan(a[i]))) a[i] = -a[i];
                        }
                    }
                } else if (op == UnaryOp::LogicalNot) {
                    for (std::size_t i = 0; i < len; ++i) {
                        a[i] = is_truthy_num(a[i]) ? 0.0 : 1.0;
                    }
                } else if (op == UnaryOp::BitwiseNot) {
                    for (std::size_t i = 0; i < len; ++i) {
                        const double v = a[i];
                        a[i] = (v == kNoDataValue || !std::isfinite(v))
                                   ? kNoDataValue
                                   : static_cast<double>(~safe_to_i64(v));
                    }
                }
                break;
            }
            case OpCode::Binary: {
                --sp;
                double* a = stack[sp - 1];
                const double* b = stack[sp];
                const auto op = static_cast<BinaryOp>(ins.operand);
                const bool any_nd = tile_has_nodata(a, len) || tile_has_nodata(b, len);

                if (op == BinaryOp::Equal) {
                    for (std::size_t i = 0; i < len; ++i) a[i] = (a[i] == b[i]) ? 1.0 : 0.0;
                    break;
                }
                if (op == BinaryOp::NotEqual) {
                    for (std::size_t i = 0; i < len; ++i) a[i] = (a[i] != b[i]) ? 1.0 : 0.0;
                    break;
                }
                if (op == BinaryOp::Xor) {
                    for (std::size_t i = 0; i < len; ++i) {
                        a[i] = (is_truthy_num(a[i]) != is_truthy_num(b[i])) ? 1.0 : 0.0;
                    }
                    break;
                }

                if (!any_nd) {
                    switch (op) {
                        case BinaryOp::Add:
                            for (std::size_t i = 0; i < len; ++i) a[i] = sanitize_out(a[i] + b[i]);
                            break;
                        case BinaryOp::Subtract:
                            for (std::size_t i = 0; i < len; ++i) a[i] = sanitize_out(a[i] - b[i]);
                            break;
                        case BinaryOp::Multiply:
                            for (std::size_t i = 0; i < len; ++i) a[i] = sanitize_out(a[i] * b[i]);
                            break;
                        case BinaryOp::Divide:
                            for (std::size_t i = 0; i < len; ++i) {
                                a[i] = (b[i] == 0.0) ? kNoDataValue : sanitize_out(a[i] / b[i]);
                            }
                            break;
                        case BinaryOp::Modulo:
                            for (std::size_t i = 0; i < len; ++i) {
                                a[i] = (b[i] == 0.0) ? 0.0 : sanitize_out(std::fmod(a[i], b[i]));
                            }
                            break;
                        case BinaryOp::Power:
                            for (std::size_t i = 0; i < len; ++i) {
                                a[i] = sanitize_out(std::pow(a[i], b[i]));
                            }
                            break;
                        case BinaryOp::Less:
                            for (std::size_t i = 0; i < len; ++i) a[i] = (a[i] < b[i]) ? 1.0 : 0.0;
                            break;
                        case BinaryOp::LessEqual:
                            for (std::size_t i = 0; i < len; ++i) a[i] = (a[i] <= b[i]) ? 1.0 : 0.0;
                            break;
                        case BinaryOp::Greater:
                            for (std::size_t i = 0; i < len; ++i) a[i] = (a[i] > b[i]) ? 1.0 : 0.0;
                            break;
                        case BinaryOp::GreaterEqual:
                            for (std::size_t i = 0; i < len; ++i) a[i] = (a[i] >= b[i]) ? 1.0 : 0.0;
                            break;
                        case BinaryOp::BitwiseAnd:
                            for (std::size_t i = 0; i < len; ++i) {
                                a[i] = static_cast<double>(safe_to_i64(a[i]) & safe_to_i64(b[i]));
                            }
                            break;
                        case BinaryOp::BitwiseOr:
                            for (std::size_t i = 0; i < len; ++i) {
                                a[i] = static_cast<double>(safe_to_i64(a[i]) | safe_to_i64(b[i]));
                            }
                            break;
                        case BinaryOp::ShiftLeft:
                            for (std::size_t i = 0; i < len; ++i) {
                                a[i] = safe_shift_left(a[i], b[i]);
                            }
                            break;
                        case BinaryOp::ShiftRight:
                            for (std::size_t i = 0; i < len; ++i) {
                                a[i] = safe_shift_right(a[i], b[i]);
                            }
                            break;
                        default:
                            break;
                    }
                } else {
                    for (std::size_t i = 0; i < len; ++i) {
                        const double x = a[i], y = b[i];
                        if (x == kNoDataValue || std::isnan(x) ||
                            y == kNoDataValue || std::isnan(y)) {
                            a[i] = kNoDataValue;
                            continue;
                        }
                        switch (op) {
                            case BinaryOp::Add:          a[i] = sanitize_out(x + y); break;
                            case BinaryOp::Subtract:     a[i] = sanitize_out(x - y); break;
                            case BinaryOp::Multiply:     a[i] = sanitize_out(x * y); break;
                            case BinaryOp::Divide:       a[i] = (y == 0.0) ? kNoDataValue : sanitize_out(x / y); break;
                            case BinaryOp::Modulo:       a[i] = (y == 0.0) ? 0.0 : sanitize_out(std::fmod(x, y)); break;
                            case BinaryOp::Power:        a[i] = sanitize_out(std::pow(x, y)); break;
                            case BinaryOp::Less:         a[i] = (x < y) ? 1.0 : 0.0; break;
                            case BinaryOp::LessEqual:    a[i] = (x <= y) ? 1.0 : 0.0; break;
                            case BinaryOp::Greater:      a[i] = (x > y) ? 1.0 : 0.0; break;
                            case BinaryOp::GreaterEqual: a[i] = (x >= y) ? 1.0 : 0.0; break;
                            case BinaryOp::BitwiseAnd:
                                a[i] = static_cast<double>(safe_to_i64(x) & safe_to_i64(y));
                                break;
                            case BinaryOp::BitwiseOr:
                                a[i] = static_cast<double>(safe_to_i64(x) | safe_to_i64(y));
                                break;
                            case BinaryOp::ShiftLeft:
                                a[i] = safe_shift_left(x, y);
                                break;
                            case BinaryOp::ShiftRight:
                                a[i] = safe_shift_right(x, y);
                                break;
                            default:                     a[i] = kNoDataValue; break;
                        }
                    }
                }
                break;
            }
            case OpCode::CallBuiltin: {
                const std::size_t argc = ins.aux;
                const std::size_t base = sp - argc;
                double* arg_ptrs[8]{};
                bool handled = false;
                if (argc <= 8) {
                    for (std::size_t k = 0; k < argc; ++k) arg_ptrs[k] = stack[base + k];
                    handled = apply_builtin_tile(static_cast<uint16_t>(ins.operand),
                                                 arg_ptrs, argc, stack[base], len);
                }
                if (!handled) {
                    std::vector<ExprValue> ev_args(argc);
                    for (std::size_t i = 0; i < len; ++i) {
                        for (std::size_t k = 0; k < argc; ++k) {
                            ev_args[k] = ExprValue(stack[base + k][i]);
                        }
                        auto r = invoke_builtin(static_cast<uint16_t>(ins.operand),
                                                ev_args, scalar_opts, rng_state);
                        stack[base][i] = (r && r->is_number()) ? r->as_number() : kNoDataValue;
                    }
                }
                sp = base + 1;
                break;
            }
            case OpCode::ToBool: {
                double* a = stack[sp - 1];
                for (std::size_t i = 0; i < len; ++i) {
                    a[i] = is_truthy_num(a[i]) ? 1.0 : 0.0;
                }
                break;
            }
            case OpCode::Pop:
                if (sp > 0) --sp;
                break;
            default:
                break;
        }
    }

    const double* res = stack[0];
    for (std::size_t i = 0; i < len; ++i) {
        out_dst[i] = res[i];
    }
}

// Fast zero-allocation scalar numeric evaluator supporting jumps (IF, ?:, &&, ||).
double eval_cell_numeric(const CompiledExpr& prog,
                         const std::vector<BoundSlot>& bound_slots,
                         const GridEvalOptions& opts,
                         double x_val,
                         double y_val,
                         std::size_t cell_index,
                         uint64_t& rng_state) noexcept {
    double stk[64];
    std::size_t sp = 0;
    const EvalOptions scalar_opts{opts.nodata_on_domain_error, opts.rng_seed};
    const bool remap_nd = opts.nodata_policy == GridNoDataPolicy::RemapToValue;
    const double remap_val = opts.nodata_remap_value;

    std::size_t ip = 0;
    const std::size_t n = prog.code.size();
    while (ip < n) {
        const Instruction& ins = prog.code[ip++];
        switch (ins.op) {
            case OpCode::PushNum:
                stk[sp++] = prog.num_constants[ins.operand];
                break;
            case OpCode::LoadVar: {
                const BoundSlot& slot = bound_slots[ins.operand];
                switch (slot.kind) {
                    case SlotKind::Grid: {
                        const double v = slot.grid_z[cell_index];
                        stk[sp++] = (remap_nd && (v == kNoDataValue || std::isnan(v))) ? remap_val : v;
                        break;
                    }
                    case SlotKind::CoordX:      stk[sp++] = x_val; break;
                    case SlotKind::CoordY:      stk[sp++] = y_val; break;
                    case SlotKind::ConstScalar:
                    case SlotKind::Unbound:     stk[sp++] = slot.scalar; break;
                }
                break;
            }
            case OpCode::Unary: {
                double& a = stk[sp - 1];
                const auto op = static_cast<UnaryOp>(ins.operand);
                if (op == UnaryOp::LogicalNot) {
                    a = is_truthy_num(a) ? 0.0 : 1.0;
                } else if (a == kNoDataValue || std::isnan(a)) {
                    a = kNoDataValue;
                } else if (op == UnaryOp::Negate) {
                    a = -a;
                } else if (op == UnaryOp::BitwiseNot) {
                    a = !std::isfinite(a) ? kNoDataValue : static_cast<double>(~safe_to_i64(a));
                }
                break;
            }
            case OpCode::Binary: {
                const double b = stk[--sp];
                double& a = stk[sp - 1];
                const auto op = static_cast<BinaryOp>(ins.operand);
                if (op == BinaryOp::Equal)    { a = (a == b) ? 1.0 : 0.0; break; }
                if (op == BinaryOp::NotEqual) { a = (a != b) ? 1.0 : 0.0; break; }
                if (op == BinaryOp::Xor)      { a = (is_truthy_num(a) != is_truthy_num(b)) ? 1.0 : 0.0; break; }
                if (a == kNoDataValue || std::isnan(a) || b == kNoDataValue || std::isnan(b)) {
                    a = kNoDataValue;
                    break;
                }
                switch (op) {
                    case BinaryOp::Add:          a = sanitize_out(a + b); break;
                    case BinaryOp::Subtract:     a = sanitize_out(a - b); break;
                    case BinaryOp::Multiply:     a = sanitize_out(a * b); break;
                    case BinaryOp::Divide:       a = (b == 0.0) ? kNoDataValue : sanitize_out(a / b); break;
                    case BinaryOp::Modulo:       a = (b == 0.0) ? 0.0 : sanitize_out(std::fmod(a, b)); break;
                    case BinaryOp::Power:        a = sanitize_out(std::pow(a, b)); break;
                    case BinaryOp::Less:         a = (a < b) ? 1.0 : 0.0; break;
                    case BinaryOp::LessEqual:    a = (a <= b) ? 1.0 : 0.0; break;
                    case BinaryOp::Greater:      a = (a > b) ? 1.0 : 0.0; break;
                    case BinaryOp::GreaterEqual: a = (a >= b) ? 1.0 : 0.0; break;
                    case BinaryOp::BitwiseAnd:
                        a = static_cast<double>(safe_to_i64(a) & safe_to_i64(b));
                        break;
                    case BinaryOp::BitwiseOr:
                        a = static_cast<double>(safe_to_i64(a) | safe_to_i64(b));
                        break;
                    case BinaryOp::ShiftLeft:
                        a = safe_shift_left(a, b);
                        break;
                    case BinaryOp::ShiftRight:
                        a = safe_shift_right(a, b);
                        break;
                    default: a = kNoDataValue; break;
                }
                break;
            }
            case OpCode::CallBuiltin: {
                const std::size_t argc = ins.aux;
                const std::size_t base = sp - argc;
                ExprValue ev_buf[16];
                std::vector<ExprValue> ev_vec;
                ExprValue* ev_ptr = ev_buf;
                if (argc > 16) {
                    ev_vec.resize(argc);
                    ev_ptr = ev_vec.data();
                }
                for (std::size_t k = 0; k < argc; ++k) ev_ptr[k] = ExprValue(stk[base + k]);
                auto r = invoke_builtin(static_cast<uint16_t>(ins.operand),
                                        std::span<const ExprValue>(ev_ptr, argc),
                                        scalar_opts, rng_state);
                stk[base] = (r && r->is_number()) ? r->as_number() : kNoDataValue;
                sp = base + 1;
                break;
            }
            case OpCode::Jump:
                ip = ins.operand;
                break;
            case OpCode::JumpIfFalse:
                if (!is_truthy_num(stk[--sp])) ip = ins.operand;
                break;
            case OpCode::JumpIfFalseKeep:
                if (!is_truthy_num(stk[sp - 1])) ip = ins.operand;
                break;
            case OpCode::JumpIfTrueKeep:
                if (is_truthy_num(stk[sp - 1])) ip = ins.operand;
                break;
            case OpCode::ToBool:
                stk[sp - 1] = is_truthy_num(stk[sp - 1]) ? 1.0 : 0.0;
                break;
            case OpCode::Pop:
                if (sp > 0) --sp;
                break;
            default:
                break;
        }
    }
    return sp > 0 ? stk[0] : kNoDataValue;
}

}  // namespace

Result<Grid2D> eval_grid(const CompiledExpr& prog,
                         std::span<const GridBinding> bindings,
                         const GridEvalOptions& opts) {
    // 1. Validate output geometry and bound grids.
    GridGeometry geom{};
    std::string crs_wkt;
    bool have_geom = false;
    if (opts.output_geom.has_value()) {
        geom = *opts.output_geom;
        have_geom = true;
    }

    std::unordered_map<std::string, const Grid2D*> grid_map;
    grid_map.reserve(bindings.size() * 2);
    for (const GridBinding& b : bindings) {
        if (b.name.empty() || b.grid == nullptr) {
            return core::make_error(ErrorCode::InvalidArgument,
                                    "GridBinding requires non-empty name and non-null Grid2D");
        }
        if (!b.grid->geom.is_valid() || !b.grid->has_consistent_size()) {
            return core::make_error(ErrorCode::InvalidArgument,
                                    "bound grid has invalid geometry or inconsistent z buffer",
                                    b.name);
        }
        if (!have_geom) {
            geom = b.grid->geom;
            crs_wkt = b.grid->crs_wkt;
            have_geom = true;
        } else {
            if (b.grid->geom.rows != geom.rows || b.grid->geom.cols != geom.cols) {
                return core::make_error(ErrorCode::InvalidArgument,
                                        "bound grid dimensions do not match output geometry",
                                        b.name);
            }
            if (crs_wkt.empty() && !b.grid->crs_wkt.empty()) crs_wkt = b.grid->crs_wkt;
        }
        grid_map[canonical_identifier(b.name)] = b.grid;
    }

    if (!have_geom || !geom.is_valid()) {
        return core::make_error(ErrorCode::InvalidArgument,
                                "valid output_geom or at least one bound Grid2D is required");
    }

    const auto checked_n = geom.checked_node_count();
    if (!checked_n.has_value()) {
        return core::make_error(ErrorCode::OutOfMemory, "grid node count overflows uint64_t");
    }

    // 2. Bind compiled variable slots.
    std::vector<BoundSlot> slots(prog.variable_names.size());
    for (std::size_t i = 0; i < prog.variable_names.size(); ++i) {
        const std::string& name = prog.variable_names[i];
        if (auto it = grid_map.find(name); it != grid_map.end()) {
            slots[i].kind = SlotKind::Grid;
            slots[i].grid_z = it->second->z.data();
        } else if (name == "X") {
            slots[i].kind = SlotKind::CoordX;
        } else if (name == "Y") {
            slots[i].kind = SlotKind::CoordY;
        } else if (name == "PI") {
            slots[i].kind = SlotKind::ConstScalar;
            slots[i].scalar = kPi;
        } else if (name == "E") {
            slots[i].kind = SlotKind::ConstScalar;
            slots[i].scalar = kE;
        } else if (name == "TRUE") {
            slots[i].kind = SlotKind::ConstScalar;
            slots[i].scalar = 1.0;
        } else if (name == "FALSE") {
            slots[i].kind = SlotKind::ConstScalar;
            slots[i].scalar = 0.0;
        } else if (name == "NODATA") {
            slots[i].kind = SlotKind::ConstScalar;
            slots[i].scalar = kNoDataValue;
        } else {
            return core::make_error(ErrorCode::InvalidArgument,
                                    "unbound variable in Grid Math expression: '" + name + "'");
        }
    }

    // 3. Allocate output grid.
    Grid2D out;
    out.geom = geom;
    out.crs_wkt = std::move(crs_wkt);
    out.z.resize(static_cast<std::size_t>(*checked_n));

    const uint64_t rows = geom.rows;
    const uint64_t cols = geom.cols;
    const double dx = geom.dx();
    const double dy = geom.dy();
    // Fast numeric paths always map domain errors to kNoDataValue; fall back to
    // the general VM evaluator when the caller requests domain error propagation.
    const bool fast_tile = opts.nodata_on_domain_error && is_straightline_numeric(prog);
    const bool fast_cell = opts.nodata_on_domain_error && !fast_tile && is_numeric_program(prog);

    JobContext local_ctx(opts.max_threads);
    JobContext& ctx = opts.job ? *opts.job : local_ctx;
    JobScheduler sched(opts.max_threads);

    std::atomic<bool> failed{false};
    std::mutex err_mu;
    core::Error first_err{};

    // Track per-chunk extents in parallel so we avoid a second 10M-cell pass!
    std::mutex ext_mu;
    double global_zmin = std::numeric_limits<double>::infinity();
    double global_zmax = -std::numeric_limits<double>::infinity();
    uint64_t global_nd = 0;

    const uint64_t grain = std::max<uint64_t>(1, rows / (sched.max_threads() * 8ULL + 1ULL));

    sched.parallel_for(rows, grain, ctx, [&](uint64_t r0, uint64_t r1, JobContext& jc) {
        if (jc.is_cancelled() || failed.load(std::memory_order_relaxed)) return;

        double local_min = std::numeric_limits<double>::infinity();
        double local_max = -std::numeric_limits<double>::infinity();
        uint64_t local_nd = 0;
        uint64_t rng = opts.rng_seed ^ (r0 * 0x9E3779B97F4A7C15ULL + 0xBF58476D1CE4E5B9ULL);

        if (fast_tile) {
            alignas(64) double tile_stack[32][kTileLen];
            for (uint64_t r = r0; r < r1; ++r) {
                if ((r & 63ULL) == 0 && jc.is_cancelled()) return;
                const double y_val = geom.ymin + static_cast<double>(r) * dy;
                const std::size_t row_off = static_cast<std::size_t>(r) * static_cast<std::size_t>(cols);
                double* row_dst = out.z.data() + row_off;

                for (uint64_t c = 0; c < cols; c += kTileLen) {
                    const std::size_t len = static_cast<std::size_t>(
                        std::min<uint64_t>(kTileLen, cols - c));
                    const double x0 = geom.xmin + static_cast<double>(c) * dx;
                    eval_tile_fast(prog, slots, opts, y_val, x0, dx,
                                   row_off + static_cast<std::size_t>(c), len,
                                   row_dst + c, tile_stack, rng);
                    for (std::size_t i = 0; i < len; ++i) {
                        const double v = row_dst[c + i];
                        if (v == kNoDataValue || std::isnan(v)) {
                            ++local_nd;
                        } else {
                            if (v < local_min) local_min = v;
                            if (v > local_max) local_max = v;
                        }
                    }
                }
            }
        } else if (fast_cell) {
            for (uint64_t r = r0; r < r1; ++r) {
                if ((r & 31ULL) == 0 && jc.is_cancelled()) return;
                const double y_val = geom.ymin + static_cast<double>(r) * dy;
                const std::size_t row_off = static_cast<std::size_t>(r) * static_cast<std::size_t>(cols);
                double* row_dst = out.z.data() + row_off;
                for (uint64_t c = 0; c < cols; ++c) {
                    const double x_val = geom.xmin + static_cast<double>(c) * dx;
                    const double v = eval_cell_numeric(
                        prog, slots, opts, x_val, y_val,
                        row_off + static_cast<std::size_t>(c), rng);
                    row_dst[c] = v;
                    if (v == kNoDataValue || std::isnan(v)) {
                        ++local_nd;
                    } else {
                        if (v < local_min) local_min = v;
                        if (v > local_max) local_max = v;
                    }
                }
            }
        } else {
            // General fallback (supports string expressions returning numeric via val/len/etc.)
            std::vector<ExprValue> ev_slots(slots.size());
            EvalContext ectx;
            ectx.slots = ev_slots;
            ectx.options.nodata_on_domain_error = opts.nodata_on_domain_error;
            ectx.options.rng_seed = opts.rng_seed;
            ectx.rng_state = rng;
            const bool remap_nd = opts.nodata_policy == GridNoDataPolicy::RemapToValue;

            for (uint64_t r = r0; r < r1; ++r) {
                if ((r & 15ULL) == 0 && (jc.is_cancelled() || failed.load(std::memory_order_relaxed))) {
                    return;
                }
                const double y_val = geom.ymin + static_cast<double>(r) * dy;
                const std::size_t row_off = static_cast<std::size_t>(r) * static_cast<std::size_t>(cols);
                double* row_dst = out.z.data() + row_off;
                for (uint64_t c = 0; c < cols; ++c) {
                    const double x_val = geom.xmin + static_cast<double>(c) * dx;
                    const std::size_t idx = row_off + static_cast<std::size_t>(c);
                    for (std::size_t s = 0; s < slots.size(); ++s) {
                        switch (slots[s].kind) {
                            case SlotKind::Grid: {
                                const double gv = slots[s].grid_z[idx];
                                ev_slots[s] = (remap_nd && core::is_nodata(gv))
                                                  ? ExprValue(opts.nodata_remap_value)
                                                  : ExprValue(gv);
                                break;
                            }
                            case SlotKind::CoordX:      ev_slots[s] = ExprValue(x_val); break;
                            case SlotKind::CoordY:      ev_slots[s] = ExprValue(y_val); break;
                            case SlotKind::ConstScalar:
                            case SlotKind::Unbound:     ev_slots[s] = ExprValue(slots[s].scalar); break;
                        }
                    }
                    auto res = eval(prog, ectx);
                    if (!res) {
                        if (!failed.exchange(true)) {
                            std::lock_guard<std::mutex> lk(err_mu);
                            first_err = res.error();
                        }
                        return;
                    }
                    const double v = res->is_number() ? res->as_number() : kNoDataValue;
                    row_dst[c] = v;
                    if (core::is_nodata(v)) {
                        ++local_nd;
                    } else {
                        if (v < local_min) local_min = v;
                        if (v > local_max) local_max = v;
                    }
                }
            }
        }

        std::lock_guard<std::mutex> lk(ext_mu);
        global_nd += local_nd;
        if (local_min < global_zmin) global_zmin = local_min;
        if (local_max > global_zmax) global_zmax = local_max;
    });

    if (ctx.is_cancelled()) {
        return core::make_error(ErrorCode::Cancelled, "Grid Math evaluation cancelled");
    }
    if (failed.load()) {
        return first_err;
    }

    out.nodata_count = global_nd;
    if (global_nd == *checked_n) {
        out.zmin = 0.0;
        out.zmax = 0.0;
    } else {
        out.zmin = global_zmin;
        out.zmax = global_zmax;
    }
    return out;
}

Result<Grid2D> eval_grid(std::string_view expression,
                         std::span<const GridBinding> bindings,
                         const GridEvalOptions& opts) {
    auto prog = compile(expression);
    if (!prog) return prog.error();
    return eval_grid(*prog, bindings, opts);
}

}  // namespace gs::expr
