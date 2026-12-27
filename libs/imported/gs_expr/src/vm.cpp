// =============================================================================
//  gs_expr/vm.cpp — Appendix A expression bytecode compiler & stack VM
//  (Task T-010).
// =============================================================================

#include "vm.hpp"
#include "expr_safe_cast.hpp"
#include "parser.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <numbers>
#include <string>
#include <utility>
#include <vector>
#include <cstddef>
#include <span>
#include <string_view>
#include <unordered_map>

namespace gs::expr {

using core::ErrorCode;
using core::Result;
using core::kNoDataValue;

namespace {

constexpr double kPi = std::numbers::pi_v<double>;
constexpr double kE = std::numbers::e_v<double>;

class Compiler {
public:
    explicit Compiler(CompileOptions opts) : opts_(opts) {}

    [[nodiscard]] Result<CompiledExpr> run(const ExprNode& root) {
        auto r = emit_node(root);
        if (!r) return r.error();
        prog_.max_stack_depth = std::max<std::size_t>(max_depth_, 1);
        return std::move(prog_);
    }

private:
    CompileOptions opts_;
    CompiledExpr prog_;
    std::unordered_map<std::string, uint32_t> var_slots_;
    std::unordered_map<std::string, uint32_t> custom_slots_;
    std::size_t cur_depth_{0};
    std::size_t max_depth_{0};

    void push_depth(std::size_t n = 1) noexcept {
        cur_depth_ += n;
        if (cur_depth_ > max_depth_) max_depth_ = cur_depth_;
    }
    void pop_depth(std::size_t n = 1) noexcept {
        cur_depth_ = (cur_depth_ >= n) ? (cur_depth_ - n) : 0;
    }

    uint32_t emit(OpCode op, uint32_t operand = 0, uint16_t aux = 0) {
        const uint32_t idx = static_cast<uint32_t>(prog_.code.size());
        prog_.code.push_back(Instruction{op, aux, operand});
        return idx;
    }

    uint32_t add_num(double v) {
        const uint32_t idx = static_cast<uint32_t>(prog_.num_constants.size());
        prog_.num_constants.push_back(v);
        return idx;
    }

    uint32_t add_str(std::string s) {
        const uint32_t idx = static_cast<uint32_t>(prog_.str_constants.size());
        prog_.str_constants.push_back(std::move(s));
        return idx;
    }

    uint32_t intern_var(const std::string& name) {
        auto it = var_slots_.find(name);
        if (it != var_slots_.end()) return it->second;
        const uint32_t slot = static_cast<uint32_t>(prog_.variable_names.size());
        prog_.variable_names.push_back(name);
        var_slots_.emplace(name, slot);
        return slot;
    }

    uint32_t intern_custom(const std::string& name) {
        auto it = custom_slots_.find(name);
        if (it != custom_slots_.end()) return it->second;
        const uint32_t slot = static_cast<uint32_t>(prog_.custom_functions.size());
        prog_.custom_functions.push_back(name);
        custom_slots_.emplace(name, slot);
        return slot;
    }

    Result<void> emit_conditional(const ExprNode& cond,
                                  const ExprNode& when_true,
                                  const ExprNode& when_false) {
        if (auto r = emit_node(cond); !r) return r;
        const uint32_t j_false = emit(OpCode::JumpIfFalse, 0);
        pop_depth();
        const std::size_t saved = cur_depth_;
        if (auto r = emit_node(when_true); !r) return r;
        const uint32_t j_end = emit(OpCode::Jump, 0);
        prog_.code[j_false].operand = static_cast<uint32_t>(prog_.code.size());
        cur_depth_ = saved;
        if (auto r = emit_node(when_false); !r) return r;
        prog_.code[j_end].operand = static_cast<uint32_t>(prog_.code.size());
        return core::ok_result();
    }

    // Emits a binary node together with the whole left-associative chain
    // hanging off its left operand (a+b+c+... is a left-deep tree). The spine
    // is walked in a loop so the native recursion depth is bounded by the
    // parser's walk-depth limit instead of the chain length; the emitted
    // bytecode is identical to a plain post-order traversal.
    Result<void> emit_binary_chain(const ExprNode& top) {
        const std::vector<const BinaryExpr*> spine = binary_left_spine(top);
        if (auto r = emit_node(*spine.back()->lhs); !r) return r;
        for (auto it = spine.rbegin(); it != spine.rend(); ++it) {
            const BinaryExpr& b = **it;
            if (b.op == BinaryOp::LogicalAnd || b.op == BinaryOp::LogicalOr) {
                const uint32_t j_short = emit(b.op == BinaryOp::LogicalAnd
                                                  ? OpCode::JumpIfFalseKeep
                                                  : OpCode::JumpIfTrueKeep,
                                              0);
                emit(OpCode::Pop);
                pop_depth();
                if (auto r = emit_node(*b.rhs); !r) return r;
                prog_.code[j_short].operand = static_cast<uint32_t>(prog_.code.size());
                emit(OpCode::ToBool);
                continue;
            }
            if (auto r = emit_node(*b.rhs); !r) return r;
            emit(OpCode::Binary, static_cast<uint32_t>(b.op));
            pop_depth();
        }
        return core::ok_result();
    }

    Result<void> emit_node(const ExprNode& node) {
        switch (node.kind()) {
            case NodeKind::Number: {
                emit(OpCode::PushNum, add_num(node.as<NumberLit>().value));
                push_depth();
                return core::ok_result();
            }
            case NodeKind::String: {
                emit(OpCode::PushStr, add_str(node.as<StringLit>().value));
                push_depth();
                return core::ok_result();
            }
            case NodeKind::Variable: {
                const auto& name = node.as<VariableRef>().name;
                // Built-in named constants (PI, E, TRUE, FALSE, NODATA) if unbound.
                // Note: keep "E" as variable so column E in worksheets still works;
                // only PI, TRUE, FALSE, NODATA are reserved constant shorthands if
                // callers don't override them. Actually load via LoadVar so variable
                // bindings can override even PI/E when desired (resolved at eval time).
                emit(OpCode::LoadVar, intern_var(name));
                push_depth();
                return core::ok_result();
            }
            case NodeKind::Unary: {
                const auto& u = node.as<UnaryExpr>();
                if (auto r = emit_node(*u.operand); !r) return r;
                emit(OpCode::Unary, static_cast<uint32_t>(u.op));
                return core::ok_result();
            }
            case NodeKind::Binary:
                return emit_binary_chain(node);
            case NodeKind::Ternary: {
                const auto& t = node.as<TernaryExpr>();
                return emit_conditional(*t.condition, *t.when_true, *t.when_false);
            }
            case NodeKind::If: {
                const auto& f = node.as<IfExpr>();
                return emit_conditional(*f.condition, *f.when_true, *f.when_false);
            }
            case NodeKind::Call: {
                const auto& c = node.as<CallExpr>();
                if (c.args.size() > 65535u) {
                    return core::make_unexpected(ErrorCode::InvalidArgument,
                                                 "too many function arguments");
                }
                for (const auto& arg : c.args) {
                    if (auto r = emit_node(*arg); !r) return r;
                }
                const BuiltinInfo* bi = find_builtin(c.callee);
                if (bi != nullptr) {
                    const int argc = static_cast<int>(c.args.size());
                    if (argc < bi->min_args || (bi->max_args >= 0 && argc > bi->max_args)) {
                        return core::make_unexpected(
                            ErrorCode::InvalidArgument,
                            "wrong argument count for '" + c.callee + "'");
                    }
                    emit(OpCode::CallBuiltin, bi->id, static_cast<uint16_t>(argc));
                } else if (opts_.allow_unknown_functions) {
                    const uint32_t cid = intern_custom(c.callee);
                    emit(OpCode::CallCustom, cid, static_cast<uint16_t>(c.args.size()));
                } else {
                    return core::make_unexpected(
                        ErrorCode::InvalidArgument,
                        "unknown function '" + c.callee + "'");
                }
                if (c.args.empty()) {
                    push_depth();
                } else {
                    pop_depth(c.args.size() - 1);
                }
                return core::ok_result();
            }
            case NodeKind::Range:
                return core::make_unexpected(
                    ErrorCode::InvalidArgument,
                    "range expression is only valid inside worksheet interval statistics");
        }
        return core::make_unexpected(ErrorCode::InvalidArgument, "unknown AST node kind");
    }
};

[[nodiscard]] Result<ExprValue> eval_unary(UnaryOp op, const ExprValue& v,
                                           const EvalOptions& opts) {
    if (!v.is_number()) {
        if (op == UnaryOp::LogicalNot) return ExprValue(v.is_truthy() ? 0.0 : 1.0);
        return core::make_error(ErrorCode::InvalidArgument,
                                "unary numeric operator applied to string");
    }
    const double x = v.as_number();
    if (core::is_nodata(x)) {
        if (op == UnaryOp::LogicalNot) return ExprValue(1.0);
        return ExprValue(kNoDataValue);
    }
    switch (op) {
        case UnaryOp::Plus:       return ExprValue(x);
        case UnaryOp::Negate:     return ExprValue(-x);
        case UnaryOp::LogicalNot: return ExprValue(x == 0.0 ? 1.0 : 0.0);
        case UnaryOp::BitwiseNot: {
            if (!std::isfinite(x)) {
                return opts.nodata_on_domain_error
                           ? Result<ExprValue>(ExprValue(kNoDataValue))
                           : core::make_error(ErrorCode::InvalidArgument, "bitwise ~ on non-finite");
            }
            const auto ix = detail::safe_to_i64(x);
            return ExprValue(static_cast<double>(~ix));
        }
    }
    return core::make_error(ErrorCode::InvalidArgument, "unknown unary op");
}

[[nodiscard]] Result<ExprValue> eval_binary(BinaryOp op, const ExprValue& lhs,
                                            const ExprValue& rhs,
                                            const EvalOptions& opts) {
    // String concatenation and lexicographical comparisons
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
        return core::make_error(ErrorCode::InvalidArgument,
                                "unsupported binary operator for string operand");
    }

    const double a = lhs.as_number();
    const double b = rhs.as_number();

    // NoData equality checks work explicitly; other arithmetic propagates NoData.
    if (op == BinaryOp::Equal) return ExprValue(a == b ? 1.0 : 0.0);
    if (op == BinaryOp::NotEqual) return ExprValue(a != b ? 1.0 : 0.0);

    if (core::is_nodata(a) || core::is_nodata(b)) {
        switch (op) {
            case BinaryOp::Xor:
                return ExprValue((lhs.is_truthy() != rhs.is_truthy()) ? 1.0 : 0.0);
            default:
                return ExprValue(kNoDataValue);
        }
    }

    auto int_domain_error = [&](const char* what) -> Result<ExprValue> {
        if (opts.nodata_on_domain_error) return ExprValue(kNoDataValue);
        return core::make_error(ErrorCode::InvalidArgument, what);
    };

    auto finish = [&](double res, const char* what) -> Result<ExprValue> {
        if (std::isnan(res) || std::isinf(res)) {
            if (opts.nodata_on_domain_error) return ExprValue(kNoDataValue);
            return core::make_error(ErrorCode::InvalidArgument, what);
        }
        return ExprValue(res);
    };

    switch (op) {
        case BinaryOp::Add:      return finish(a + b, "addition overflow");
        case BinaryOp::Subtract: return finish(a - b, "subtraction overflow");
        case BinaryOp::Multiply: return finish(a * b, "multiplication overflow");
        case BinaryOp::Divide:
            if (b == 0.0) {
                if (opts.nodata_on_domain_error) return ExprValue(kNoDataValue);
                return core::make_error(ErrorCode::InvalidArgument, "division by zero");
            }
            return finish(a / b, "division overflow");
        case BinaryOp::Modulo:
            // Appendix A consistent with fmod(x, 0) == 0.
            if (b == 0.0) return ExprValue(0.0);
            return finish(std::fmod(a, b), "modulo domain error");
        case BinaryOp::Power:
            return finish(std::pow(a, b), "power domain error");
        case BinaryOp::ShiftLeft: {
            if (!detail::is_integral_convertible(a) || !detail::is_integral_convertible(b)) {
                return int_domain_error("bitwise << on non-finite");
            }
            const auto ia = detail::safe_to_i64(a);
            const auto ib = detail::safe_to_i64(b);
            if (ib < 0 || ib >= 63) return ExprValue(0.0);
            return ExprValue(static_cast<double>(detail::shl_i64(ia, ib)));
        }
        case BinaryOp::ShiftRight: {
            if (!detail::is_integral_convertible(a) || !detail::is_integral_convertible(b)) {
                return int_domain_error("bitwise >> on non-finite");
            }
            const auto ia = detail::safe_to_i64(a);
            const auto ib = detail::safe_to_i64(b);
            if (ib < 0 || ib >= 63) return ExprValue(ia < 0 ? -1.0 : 0.0);
            return ExprValue(static_cast<double>(ia >> ib));
        }
        case BinaryOp::Less:         return ExprValue(a < b ? 1.0 : 0.0);
        case BinaryOp::LessEqual:    return ExprValue(a <= b ? 1.0 : 0.0);
        case BinaryOp::Greater:      return ExprValue(a > b ? 1.0 : 0.0);
        case BinaryOp::GreaterEqual: return ExprValue(a >= b ? 1.0 : 0.0);
        case BinaryOp::BitwiseAnd: {
            if (!detail::is_integral_convertible(a) || !detail::is_integral_convertible(b)) {
                return int_domain_error("bitwise & on non-finite");
            }
            const auto ia = detail::safe_to_i64(a);
            const auto ib = detail::safe_to_i64(b);
            return ExprValue(static_cast<double>(ia & ib));
        }
        case BinaryOp::BitwiseOr: {
            if (!detail::is_integral_convertible(a) || !detail::is_integral_convertible(b)) {
                return int_domain_error("bitwise | on non-finite");
            }
            const auto ia = detail::safe_to_i64(a);
            const auto ib = detail::safe_to_i64(b);
            return ExprValue(static_cast<double>(ia | ib));
        }
        case BinaryOp::Xor:
            return ExprValue(((a != 0.0) != (b != 0.0)) ? 1.0 : 0.0);
        case BinaryOp::LogicalAnd:
            return ExprValue((a != 0.0 && b != 0.0) ? 1.0 : 0.0);
        case BinaryOp::LogicalOr:
            return ExprValue((a != 0.0 || b != 0.0) ? 1.0 : 0.0);
        case BinaryOp::Equal:
        case BinaryOp::NotEqual:
            break;
    }
    return core::make_error(ErrorCode::InvalidArgument, "unknown binary op");
}

}  // namespace

int CompiledExpr::variable_slot(std::string_view canonical_upper_name) const noexcept {
    for (std::size_t i = 0; i < variable_names.size(); ++i) {
        if (variable_names[i] == canonical_upper_name) {
            return static_cast<int>(i);
        }
    }
    return -1;
}

Result<CompiledExpr> compile(const ExprNode& root, const CompileOptions& opts) {
    Compiler c(opts);
    return c.run(root);
}

Result<CompiledExpr> compile(std::string_view src, const CompileOptions& opts) {
    auto ast = parse(src);
    if (!ast) return ast.error();
    return compile(**ast, opts);
}

Result<ExprValue> eval(const CompiledExpr& prog, EvalContext& ctx) {
    std::vector<ExprValue> stack;
    stack.reserve(prog.max_stack_depth + 4);

    std::size_t ip = 0;
    const std::size_t n = prog.code.size();
    while (ip < n) {
        const Instruction& ins = prog.code[ip++];
        switch (ins.op) {
            case OpCode::PushNum:
                stack.emplace_back(prog.num_constants[ins.operand]);
                break;
            case OpCode::PushStr:
                stack.emplace_back(prog.str_constants[ins.operand]);
                break;
            case OpCode::LoadVar: {
                const uint32_t slot = ins.operand;
                if (slot < ctx.slots.size()) {
                    stack.push_back(ctx.slots[slot]);
                    break;
                }
                const std::string& name = prog.variable_names[slot];
                if (ctx.vars != nullptr) {
                    if (auto it = ctx.vars->find(name); it != ctx.vars->end()) {
                        stack.push_back(it->second);
                        break;
                    }
                }
                // Built-in constant fallbacks if not shadowed by a variable.
                if (name == "PI") {
                    stack.emplace_back(kPi);
                } else if (name == "E") {
                    stack.emplace_back(kE);
                } else if (name == "TRUE") {
                    stack.emplace_back(1.0);
                } else if (name == "FALSE") {
                    stack.emplace_back(0.0);
                } else if (name == "NODATA") {
                    stack.emplace_back(kNoDataValue);
                } else {
                    return core::make_error(ErrorCode::InvalidArgument,
                                            "unbound variable '" + name + "'");
                }
                break;
            }
            case OpCode::Unary: {
                if (stack.empty()) {
                    return core::make_error(ErrorCode::InvalidArgument, "stack underflow");
                }
                auto r = eval_unary(static_cast<UnaryOp>(ins.operand), stack.back(), ctx.options);
                if (!r) return r.error();
                stack.back() = std::move(*r);
                break;
            }
            case OpCode::Binary: {
                if (stack.size() < 2) {
                    return core::make_error(ErrorCode::InvalidArgument, "stack underflow");
                }
                ExprValue rhs = std::move(stack.back());
                stack.pop_back();
                auto r = eval_binary(static_cast<BinaryOp>(ins.operand), stack.back(), rhs,
                                     ctx.options);
                if (!r) return r.error();
                stack.back() = std::move(*r);
                break;
            }
            case OpCode::CallBuiltin: {
                const std::size_t argc = ins.aux;
                if (stack.size() < argc) {
                    return core::make_error(ErrorCode::InvalidArgument, "stack underflow");
                }
                const std::size_t base = stack.size() - argc;
                std::span<const ExprValue> arg_span(stack.data() + base, argc);
                auto r = invoke_builtin(static_cast<uint16_t>(ins.operand), arg_span,
                                        ctx.options, ctx.rng_state);
                if (!r) return r.error();
                stack.resize(base);
                stack.push_back(std::move(*r));
                break;
            }
            case OpCode::CallCustom: {
                const std::size_t argc = ins.aux;
                if (stack.size() < argc) {
                    return core::make_error(ErrorCode::InvalidArgument, "stack underflow");
                }
                if (!ctx.custom_fn) {
                    return core::make_error(
                        ErrorCode::InvalidArgument,
                        "no handler for function '" + prog.custom_functions[ins.operand] + "'");
                }
                const std::size_t base = stack.size() - argc;
                std::span<const ExprValue> arg_span(stack.data() + base, argc);
                auto r = ctx.custom_fn(prog.custom_functions[ins.operand], arg_span);
                if (!r) return r.error();
                stack.resize(base);
                stack.push_back(std::move(*r));
                break;
            }
            case OpCode::Jump:
                ip = ins.operand;
                break;
            case OpCode::JumpIfFalse: {
                if (stack.empty()) {
                    return core::make_error(ErrorCode::InvalidArgument, "stack underflow");
                }
                const bool truthy = stack.back().is_truthy();
                stack.pop_back();
                if (!truthy) ip = ins.operand;
                break;
            }
            case OpCode::JumpIfFalseKeep: {
                if (stack.empty()) {
                    return core::make_error(ErrorCode::InvalidArgument, "stack underflow");
                }
                if (!stack.back().is_truthy()) ip = ins.operand;
                break;
            }
            case OpCode::JumpIfTrueKeep: {
                if (stack.empty()) {
                    return core::make_error(ErrorCode::InvalidArgument, "stack underflow");
                }
                if (stack.back().is_truthy()) ip = ins.operand;
                break;
            }
            case OpCode::ToBool: {
                if (stack.empty()) {
                    return core::make_error(ErrorCode::InvalidArgument, "stack underflow");
                }
                stack.back() = ExprValue(stack.back().is_truthy() ? 1.0 : 0.0);
                break;
            }
            case OpCode::Pop:
                if (!stack.empty()) stack.pop_back();
                break;
        }
    }

    if (stack.size() != 1) {
        return core::make_error(ErrorCode::InvalidArgument, "invalid final VM stack depth");
    }
    return std::move(stack.back());
}

Result<ExprValue> eval_expression(std::string_view src,
                                  const std::unordered_map<std::string, ExprValue>& vars,
                                  const EvalOptions& opts) {
    auto prog = compile(src);
    if (!prog) return prog.error();

    // Normalize caller variable keys to canonical uppercase.
    std::unordered_map<std::string, ExprValue> upper_vars;
    upper_vars.reserve(vars.size());
    for (const auto& [k, v] : vars) {
        upper_vars.emplace(canonical_identifier(k), v);
    }

    EvalContext ctx;
    ctx.vars = &upper_vars;
    ctx.options = opts;
    ctx.rng_state = opts.rng_seed;
    return eval(*prog, ctx);
}

}  // namespace gs::expr
