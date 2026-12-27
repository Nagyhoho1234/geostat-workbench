#pragma once
// =============================================================================
//  gs_expr/vm.hpp — Bytecode compiler & stack VM for Appendix A expressions
//  (Task T-010, Spec Appendix A "Mathematical Functions").
//
//  Compiles a parsed ExprNode AST into flat stack bytecode with integer-indexed
//  variable slots (so T-011 can evaluate 10M grid cells with zero hash lookups)
//  and short-circuit jumps for && / || / ?: / IF().
// =============================================================================

#include "ast.hpp"
#include "builtins.hpp"

#include <gs/core/types.hpp>

#include <cstdint>
#include <functional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>
#include <cstddef>

namespace gs::expr {

enum class OpCode : uint8_t {
    PushNum = 0,       // operand = index in num_constants
    PushStr,           // operand = index in str_constants
    LoadVar,           // operand = index in variable_names
    Unary,             // operand = static_cast<uint32_t>(UnaryOp)
    Binary,            // operand = static_cast<uint32_t>(BinaryOp)
    CallBuiltin,       // operand = builtin_id, aux = argc
    CallCustom,        // operand = index in custom_names, aux = argc
    Jump,              // operand = target ip
    JumpIfFalse,       // pops top; if falsy jump to target ip
    JumpIfFalseKeep,   // peeks top; if falsy jump (keeps value for &&)
    JumpIfTrueKeep,    // peeks top; if truthy jump (keeps value for ||)
    ToBool,            // converts top of stack to 0.0 / 1.0
    Pop                // discards top of stack
};

struct Instruction {
    OpCode op{OpCode::Pop};
    uint16_t aux{0};
    uint32_t operand{0};
};

// Compiled bytecode program; immutable and thread-safe to evaluate concurrently
// across TBB worker threads.
struct CompiledExpr {
    std::vector<Instruction> code;
    std::vector<double> num_constants;
    std::vector<std::string> str_constants;
    // Canonical uppercase variable names referenced by this expression.
    // Slot indices correspond directly to EvalContext::slots when provided.
    std::vector<std::string> variable_names;
    // External (non-builtin) function names resolved via EvalContext::custom_fn.
    std::vector<std::string> custom_functions;
    std::size_t max_stack_depth{0};

    [[nodiscard]] int variable_slot(std::string_view canonical_upper_name) const noexcept;
};

using CustomFnHandler =
    std::function<core::Result<ExprValue>(std::string_view name, std::span<const ExprValue> args)>;

// Evaluation environment passed to eval(). Supports either fast pre-bound slot
// arrays (`slots` matching `CompiledExpr::variable_names`) or a name map.
struct EvalContext {
    std::span<const ExprValue> slots{};
    const std::unordered_map<std::string, ExprValue>* vars{nullptr};
    CustomFnHandler custom_fn{};
    EvalOptions options{};
    uint64_t rng_state{0x9E3779B97F4A7C15ULL};
};

// Compile options (allows T-011 to permit worksheet interval functions).
struct CompileOptions {
    bool allow_unknown_functions{false};
};

// Compile a parsed AST into flat bytecode.
[[nodiscard]] core::Result<CompiledExpr> compile(const ExprNode& root,
                                                 const CompileOptions& opts = {});

// Convenience: parse + compile in one call.
[[nodiscard]] core::Result<CompiledExpr> compile(std::string_view src,
                                                 const CompileOptions& opts = {});

// Evaluate a compiled expression in the given context (thread-safe if each
// thread supplies its own EvalContext).
[[nodiscard]] core::Result<ExprValue> eval(const CompiledExpr& prog, EvalContext& ctx);

// Convenience: parse + compile + evaluate with a variable map.
[[nodiscard]] core::Result<ExprValue> eval_expression(
    std::string_view src,
    const std::unordered_map<std::string, ExprValue>& vars = {},
    const EvalOptions& opts = {});

}  // namespace gs::expr
